#include "PluginEditor.h"
#include "BinaryData.h"

using namespace juce;

#if JUCE_WINDOWS || defined (MW_CHECK_WIN)
// Windows web view (Edge WebView2) starts its browser process when the first view opens and shuts it down when the last one
// closes. A host destroys the plugin window whenever you switch away from it, so every return paid for a cold start. This keeps one
// tiny blank view alive, off screen, for ten minutes after the last window use, so the browser process stays warm and the page
// itself comes back much faster. (The page cannot be kept: the view is bound to the window it was made in.)
namespace
{
    WebBrowserComponent::Options::WinWebView2 webView2Options()
    {
        return WebBrowserComponent::Options::WinWebView2{}
            .withUserDataFolder (File::getSpecialLocation (File::tempDirectory).getChildFile ("MicroWavetableWebView"))
            .withStatusBarDisabled().withBuiltInErrorPageDisabled();
    }

    struct WarmWebView : private Timer
    {
        void touch()
        {
            if (host == nullptr)
            {
                using Opt = WebBrowserComponent::Options;
                host = std::make_unique<Component>();
                view = std::make_unique<WebBrowserComponent> (Opt{}.withBackend (Opt::Backend::webview2).withWinWebView2Options (webView2Options()));
                host->setSize (64, 64);
                host->addAndMakeVisible (*view);
                view->setBounds (0, 0, 64, 64);
                host->addToDesktop (ComponentPeer::windowIsTemporary | ComponentPeer::windowIgnoresMouseClicks | ComponentPeer::windowIgnoresKeyPresses);
                host->setTopLeftPosition (-32000, -32000);
                host->setVisible (true);
                view->goToURL ("about:blank");
            }
            startTimer (10 * 60 * 1000);
        }
        ~WarmWebView() override { stopTimer(); view.reset(); host.reset(); }
    private:
        void timerCallback() override { stopTimer(); view.reset(); host.reset(); }
        std::unique_ptr<Component> host;
        std::unique_ptr<WebBrowserComponent> view;
    };

    std::shared_ptr<WarmWebView> getWarmWebView()
    {
        static std::weak_ptr<WarmWebView> shared;
        auto p = shared.lock();
        if (p == nullptr) { p = std::make_shared<WarmWebView>(); shared = p; }
        return p;
    }
}
#endif

MicrowaveEditor::MicrowaveEditor (MicrowaveProcessor& p) : AudioProcessorEditor (&p), proc (p)
{
   #if JUCE_WINDOWS || defined (MW_CHECK_WIN)
    { auto warm = getWarmWebView(); warm->touch(); proc.keepWarm = warm; }
   #endif
    using Opt = WebBrowserComponent::Options;
    Opt opts = Opt{}
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider ([this] (const String& path) { return provide (path); })
        .withEventListener ("mw", [this] (const var& v) { onMessage (v); });
   #if JUCE_WINDOWS || defined (MW_CHECK_WIN)
    opts = opts.withBackend (Opt::Backend::webview2)
               .withWinWebView2Options (webView2Options());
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
    o->setProperty ("pp", proc.uiPos.load());
    o->setProperty ("hold", proc.uiHold.load());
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
    o->setProperty ("pp", proc.uiPos.load());
    o->setProperty ("hold", proc.uiHold.load());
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
    else if (t == "export")  exportWavetable();
    else if (t == "free")    proc.pushCommand ({ C::Free, 0, 0, 0.0 });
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

// One cycle per frame, in turntable order, as a standard wavetable WAV that Serum, Vital, Surge and others can load.
void MicrowaveEditor::exportWavetable()
{
    auto fail = [this] (const char* msg) { DynamicObject::Ptr o = new DynamicObject(); o->setProperty ("t", "error"); o->setProperty ("msg", String (msg)); emit (o); };
    auto table = std::make_shared<std::vector<float>>();
    if (! proc.getExportTable (*table)) { fail (proc.scanResult.load() == 2 ? "NO LINE TO EXPORT" : "STILL SCANNING"); return; }

    const auto name = proc.getMesh().name;
    const auto start = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile (File::createLegalFileName (name.toLowerCase().replaceCharacter (' ', '_')) + ".wav");
    chooser = std::make_shared<FileChooser> ("Export wavetable", start, "*.wav");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
        [safe = Component::SafePointer<MicrowaveEditor> (this), table, name] (const FileChooser& fc)
        {
            auto file = fc.getResult();
            if (safe == nullptr || file == File()) return;
            file = file.withFileExtension ("wav");
            const auto wav = mw::makeWavetableWav (table->data(), mw::FRAMES, mw::TABLE_SIZE, 44100, name.toStdString());
            const bool ok = file.replaceWithData (wav.data(), wav.size());
            DynamicObject::Ptr o = new DynamicObject();
            if (ok) { o->setProperty ("t", "exported"); o->setProperty ("file", file.getFileName()); }
            else    { o->setProperty ("t", "error");    o->setProperty ("msg", "CANNOT WRITE FILE"); }
            safe->emit (o);
        });
}
