#include "PluginEditor.h"
#include "BinaryData.h"

using namespace juce;

MicrowaveEditor::MicrowaveEditor (MicrowaveProcessor& p) : AudioProcessorEditor (&p), proc (p)
{
    using Opt = WebBrowserComponent::Options;
    Opt opts = Opt{}
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider ([this] (const String& path) { return provide (path); })
        .withEventListener ("mw", [this] (const var& v) { onMessage (v); });
   #if JUCE_WINDOWS
    opts = opts.withBackend (Opt::Backend::webview2)
               .withWinWebView2Options (Opt::WinWebView2{}
                   .withUserDataFolder (File::getSpecialLocation (File::tempDirectory).getChildFile ("MicrowaveSynthWebView"))
                   .withStatusBarDisabled()
                   .withBuiltInErrorPageDisabled());
   #endif
    web = std::make_unique<WebBrowserComponent> (opts);
    addAndMakeVisible (*web);
    web->goToURL (WebBrowserComponent::getResourceProviderRoot());

    setResizable (true, true);
    setResizeLimits (480, 440, 2400, 2000);
    setSize (1000, 840);
    startTimerHz (40);
}

MicrowaveEditor::~MicrowaveEditor()
{
    stopTimer();
    if (grabbing) proc.pushCommand ({ MicrowaveProcessor::Command::Release, 0, 0, 0.0 });   // never leave the turntable held with no hand on it
}

void MicrowaveEditor::resized() { web->setBounds (getLocalBounds()); }
void MicrowaveEditor::paint (Graphics& g) { g.fillAll (Colour (0xff1b1815)); }

//==============================================================================
std::optional<WebBrowserComponent::Resource> MicrowaveEditor::provide (const String& path)
{
    auto make = [] (const char* data, int size, const char* mime)
    {
        WebBrowserComponent::Resource r;
        r.data.resize ((size_t) size);
        std::memcpy (r.data.data(), data, (size_t) size);
        r.mimeType = mime;
        return r;
    };
    if (path == "/" || path == "/index.html") return make (BinaryData::index_html, BinaryData::index_htmlSize, "text/html");
    if (path == "/three.min.js")              return make (BinaryData::three_min_js, BinaryData::three_min_jsSize, "text/javascript");
    return std::nullopt;
}

void MicrowaveEditor::emit (DynamicObject::Ptr o)
{
    if (web != nullptr) web->emitEventIfBrowserIsVisible ("mw", var (o.get()));
}

void MicrowaveEditor::sendParams (bool force, DynamicObject& into)
{
    for (int i = 0; i < ids.size(); ++i)
    {
        auto* rp = proc.apvts.getRawParameterValue (ids[i]);
        const float v = rp->load();
        if (force || ! haveSent[i] || v != lastSent[i]) { into.setProperty (ids[i], (double) v); lastSent[i] = v; haveSent[i] = true; }
    }
}

void MicrowaveEditor::sendHello()
{
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("t", "hello");
    DynamicObject::Ptr prm = new DynamicObject();
    sendParams (true, *prm);
    o->setProperty ("params", var (prm.get()));
    const auto m = proc.getMesh();
    DynamicObject::Ptr mo = new DynamicObject();
    mo->setProperty ("b64", Base64::toBase64 (m.raw.data(), m.raw.size() * sizeof (float)));
    mo->setProperty ("up", String::charToString ((juce_wchar) m.up));
    mo->setProperty ("name", m.name);
    mo->setProperty ("shape", m.shape);
    o->setProperty ("mesh", var (mo.get()));
    o->setProperty ("spin", proc.uiSpin.load());
    lastMeshSerial = proc.meshSerial.load();
    emit (o);
}

void MicrowaveEditor::timerCallback()
{
    if (! pageReady) return;
    if (lastMeshSerial != proc.meshSerial.load()) { sendHello(); return; }     // the host loaded a song while the window was open

    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("t", "pos");
    o->setProperty ("spin", proc.uiSpin.load());
    o->setProperty ("vel", proc.uiVel.load());
    o->setProperty ("scan", (double) proc.scanProgress.load());
    o->setProperty ("res", proc.scanResult.load());
    Array<var> held;
    const auto lo = proc.heldLo.load(), hi = proc.heldHi.load();
    for (int n = 0; n < 128; ++n) if ((n < 64 ? (lo >> n) : (hi >> (n - 64))) & 1ull) held.add (n);
    o->setProperty ("held", held);
    o->setProperty ("top", proc.topNote.load());
    DynamicObject::Ptr prm = new DynamicObject();
    sendParams (false, *prm);
    if (prm->getProperties().size() > 0) o->setProperty ("params", var (prm.get()));
    emit (o);
}

void MicrowaveEditor::onMessage (const var& v)
{
    const auto t = v["t"].toString();
    using C = MicrowaveProcessor::Command;
    if (t == "ready") { pageReady = true; sendHello(); }
    else if (t == "param")
    {
        if (auto* p = proc.apvts.getParameter (v["id"].toString()))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (double) v["v"]));
    }
    else if (t == "gesture")
    {
        if (auto* p = proc.apvts.getParameter (v["id"].toString()))
        {
            if ((bool) v["on"]) p->beginChangeGesture(); else p->endChangeGesture();
        }
    }
    else if (t == "mesh")
    {
        MemoryOutputStream bytes;
        if (! Base64::convertFromBase64 (bytes, v["b64"].toString()) || bytes.getDataSize() < 27 * 4) return;
        std::vector<float> raw (bytes.getDataSize() / sizeof (float));
        std::memcpy (raw.data(), bytes.getData(), raw.size() * sizeof (float));
        const auto up = v["up"].toString();
        proc.setMesh (std::move (raw), up.isEmpty() ? 'z' : (char) up[0], v["name"].toString().substring (0, 24), v["shape"].toString().substring (0, 24));
        lastMeshSerial = proc.meshSerial.load();                           // the page already has this object: no need to echo it back
    }
    else if (t == "note")
    {
        proc.pushCommand ({ (bool) v["on"] ? C::NoteOn : C::NoteOff, (int) v["id"], (int) v["midi"], 0.0 });
    }
    else if (t == "open")    openFile();
    else if (t == "phase")   proc.pushCommand ({ C::Phase, 0, 0, (double) v["v"] });
    else if (t == "grab")    { grabbing = true;  proc.pushCommand ({ C::Grab, 0, 0, (double) v["v"] }); }
    else if (t == "release") { grabbing = false; proc.pushCommand ({ C::Release, 0, 0, (double) v["vel"] }); }
}

// Opening a file is done natively: file dialogs inside a web view embedded in a plugin window are unreliable across hosts.
void MicrowaveEditor::openFile()
{
    chooser = std::make_shared<FileChooser> ("Choose an STL file", File(), "*.stl");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                          [safe = Component::SafePointer<MicrowaveEditor> (this)] (const FileChooser& fc) { const auto f = fc.getResult(); if (safe != nullptr && f.existsAsFile()) safe->loadFile (f); });
}

void MicrowaveEditor::loadFile (const File& f)
{
    MemoryBlock bytes;
    const char* err = nullptr;
    std::vector<float> raw;
    if (f.getSize() > 200 * 1024 * 1024) err = "FILE TOO BIG";
    else if (! f.loadFileAsData (bytes)) err = "CANNOT READ FILE";
    else mw::parseSTL ((const uint8_t*) bytes.getData(), bytes.getSize(), raw, err);
    if (! raw.empty())
    {
        proc.setMesh (std::move (raw), 'z', f.getFileNameWithoutExtension().toUpperCase().substring (0, 18).replaceCharacters ("_", " "), {});
        lastMeshSerial = -1;                                               // tell the page about its new object on the next tick
        return;
    }
    DynamicObject::Ptr o = new DynamicObject();
    o->setProperty ("t", "error"); o->setProperty ("msg", String (err ? err : "CANNOT READ FILE"));
    emit (o);
}
