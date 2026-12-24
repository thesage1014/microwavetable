#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"

using namespace juce;

//==============================================================================
AudioProcessorValueTreeState::ParameterLayout MicrowaveProcessor::createLayout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "speed", 1 }, "Speed", NormalisableRange<float> (-1.f, 1.f, 0.f), 0.296f,
        AudioParameterFloatAttributes().withLabel ("rev/s")
            .withStringFromValueFunction ([] (float v, int) { const double s = speedOf (v), a = std::abs (s); return String (s < 0 ? "-" : "") + String (a, a < 1 ? 2 : 1) + "/S"; })
            .withValueFromStringFunction ([] (const String& t) { const double s = t.getDoubleValue(); return (float) (s < 0 ? -1 : 1) * (float) std::cbrt (std::abs (s) / 5.0); })));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "volume", 1 }, "Volume", NormalisableRange<float> (0.f, 1.f), 0.7f,
        AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100)) + "%"; })));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "distort", 1 }, "Distort", NormalisableRange<float> (0.f, 1.f), 0.25f,
        AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100)) + "%"; })));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "legato", 1 }, "Legato", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "run", 1 }, "Turntable Running", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "restart", 1 }, "Restart Turntable On Note", false));

    // Turntable position: the dial angle as a 0..1 control, so a knob, a MIDI controller or host automation can scrub the wavetable.
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "position", 1 }, "Turntable Position", NormalisableRange<float> (0.f, 1.f), 0.f,
        AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100)) + "%"; })));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "midiPos", 1 }, "MIDI Controls Position", true));
    l.add (std::make_unique<AudioParameterInt> (ParameterID { "posCC", 1 }, "Position CC Number", 0, 127, 1));
    l.add (std::make_unique<AudioParameterInt> (ParameterID { "posCh", 1 }, "Position MIDI Channel", 0, 16, 0,
        AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) { return v == 0 ? String ("Omni") : String (v); })));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "posHold", 1 }, "Hold Turntable At Position", true));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { "posInvert", 1 }, "Invert Position", false));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "posSmooth", 1 }, "Position Smoothing", NormalisableRange<float> (0.f, 500.f, 1.f), 30.f,
        AudioParameterFloatAttributes().withLabel ("ms")));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "posSpan", 1 }, "Position Span", NormalisableRange<float> (0.25f, 4.f), 1.f,
        AudioParameterFloatAttributes().withLabel ("turns")));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "posOffset", 1 }, "Position Offset", NormalisableRange<float> (0.f, 360.f, 1.f), 0.f,
        AudioParameterFloatAttributes().withLabel ("deg")));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { "posResume", 1 }, "Resume Spin After", NormalisableRange<float> (0.f, 10.f), 0.f,
        AudioParameterFloatAttributes().withLabel ("s").withStringFromValueFunction ([] (float v, int) { return v < 0.05f ? String ("Never") : String (v, 1) + " s"; })));
    return l;
}

MicrowaveProcessor::MicrowaveProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", AudioChannelSet::stereo(), true)),
      Thread ("Microwave scanner"),
      apvts (*this, nullptr, "STATE", createLayout())
{
    pSpeed = apvts.getRawParameterValue ("speed");   pVol = apvts.getRawParameterValue ("volume");
    pDist = apvts.getRawParameterValue ("distort");  pLegato = apvts.getRawParameterValue ("legato");
    pRun = apvts.getRawParameterValue ("run");       pRestart = apvts.getRawParameterValue ("restart");
    pPos = apvts.getRawParameterValue ("position");  pMidiPos = apvts.getRawParameterValue ("midiPos");
    pCC = apvts.getRawParameterValue ("posCC");      pCh = apvts.getRawParameterValue ("posCh");
    pHold = apvts.getRawParameterValue ("posHold");  pInv = apvts.getRawParameterValue ("posInvert");
    pSmooth = apvts.getRawParameterValue ("posSmooth"); pSpan = apvts.getRawParameterValue ("posSpan");
    pOff = apvts.getRawParameterValue ("posOffset"); pResume = apvts.getRawParameterValue ("posResume");
    for (auto& r : retired) r.store (nullptr);

    // the start object is the bunny, so a fresh instance makes sound before any window is opened
    MeshInfo m;
    m.raw.resize (BinaryData::bunny_rawSize / 4);
    std::memcpy (m.raw.data(), BinaryData::bunny_raw, (size_t) BinaryData::bunny_rawSize);
    startThread (Thread::Priority::background);
    setMesh (std::move (m.raw), 'z', "BUNNY", "bunny");
}

MicrowaveProcessor::~MicrowaveProcessor()
{
    jobSerial++;                                    // cancels a build in progress
    signalThreadShouldExit(); notify();
    stopThread (4000);
    if (auto* p = pending.exchange (nullptr)) delete p;
    delete current;
    collectRetired();
}

//==============================================================================
// bank builder thread
void MicrowaveProcessor::setMesh (std::vector<float> raw, char up, const String& name, const String& shape)
{
    {
        const ScopedLock sl (meshLock);
        mesh.raw = std::move (raw); mesh.up = up; mesh.name = name; mesh.shape = shape;
    }
    startBuild();
    meshSerial++;
}

void MicrowaveProcessor::startBuild()
{
    {
        const ScopedLock sl (jobLock);
        { const ScopedLock sm (meshLock); jobRaw = mesh.raw; jobUp = mesh.up; }
        jobSerial++;
    }
    scanProgress = 0.f; scanResult = 0;
    notify();
}

void MicrowaveProcessor::run()
{
    int done = -1;
    while (! threadShouldExit())
    {
        if (done == jobSerial.load()) { wait (-1); continue; }
        std::vector<float> raw; char up; int serial;
        { const ScopedLock sl (jobLock); raw = jobRaw; up = jobUp; serial = jobSerial.load(); }
        done = serial;
        if (raw.size() < 27) { scanProgress = -1.f; scanResult = 2; continue; }

        auto m = mw::orient (raw.data(), (int) raw.size(), up);
        auto cancelled = [&] (float p) { scanProgress = p; return ! threadShouldExit() && jobSerial.load() == serial; };
        auto bank = mw::buildBank (m, cancelled);
        if (threadShouldExit() || jobSerial.load() != serial) continue;          // a newer object has been chosen
        collectRetired();
        if (bank.empty()) { scanProgress = -1.f; scanResult = 2; continue; }      // the laser saw nothing
        {
            const ScopedLock sl (exportLock);                                           // keep the fullest copy of each frame for exporting
            exportTable.resize ((size_t) mw::FRAMES * mw::TABLE_SIZE);
            for (int f = 0; f < mw::FRAMES; ++f)
                std::memcpy (exportTable.data() + (size_t) f * mw::TABLE_SIZE, bank.data() + (size_t) f * mw::LEVELS * mw::TABLE_SIZE, sizeof (float) * mw::TABLE_SIZE);
        }
        auto* b = new BankData { std::move (bank) };
        if (auto* old = pending.exchange (b)) delete old;                          // never picked up: just replace it
        scanProgress = -1.f; scanResult = 1;
    }
}

bool MicrowaveProcessor::getExportTable (std::vector<float>& out) const
{
    if (scanProgress.load() >= 0.f || scanResult.load() != 1) return false;
    const ScopedLock sl (exportLock);
    out = exportTable;
    return ! out.empty();
}

void MicrowaveProcessor::retire (BankData* old)
{
    if (! old) return;
    for (auto& r : retired)
    {
        BankData* expected = nullptr;
        if (r.compare_exchange_strong (expected, old)) return;
    }
    // all slots full cannot happen in practice (the builder empties them before every build); leaking beats blocking the audio thread
}

void MicrowaveProcessor::collectRetired()
{
    for (auto& r : retired) if (auto* p = r.exchange (nullptr)) delete p;
}

//==============================================================================
void MicrowaveProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate;
    auto v = std::make_unique<mw::Voice> (sampleRate);
    if (current) v->setBank (current->d.data());
    voice = std::move (v);
    snapVel = true; held.clear(); publishHeld();
    resyncPos = true;
}

bool MicrowaveProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto o = l.getMainOutputChannelSet();
    return o == AudioChannelSet::stereo() || o == AudioChannelSet::mono();
}

void MicrowaveProcessor::pushCommand (const Command& c)
{
    const ScopedLock sl (fifoLock);
    int s1, n1, s2, n2;
    fifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 + n2 < 1) return;
    fifoData[n1 > 0 ? s1 : s2] = c;
    fifo.finishedWrite (1);
}

void MicrowaveProcessor::publishHeld()
{
    uint64_t lo = 0, hi = 0;
    for (auto& h : held) { if (h.midi < 64) lo |= 1ull << h.midi; else if (h.midi < 128) hi |= 1ull << (h.midi - 64); }
    heldLo.store (lo); heldHi.store (hi);
    topNote.store (held.empty() ? -1 : held.back().midi);
}

void MicrowaveProcessor::playTop (bool forceRetrig)
{
    if (held.empty()) { voice->gateOff(); return; }
    const bool legato = pLegato->load() > 0.5f;
    const double f = 440.0 * std::pow (2.0, (held.back().midi - 69) / 12.0);
    voice->noteOn (f, legato ? 0.07 : 0.0, forceRetrig || ! legato);
}

void MicrowaveProcessor::noteOn (int id, int midi)
{
    for (size_t i = 0; i < held.size(); ++i) if (held[i].id == id) { held.erase (held.begin() + (long) i); break; }
    const bool wasEmpty = held.empty();
    if (held.size() >= 32) held.erase (held.begin());
    held.push_back ({ id, midi });
    if (wasEmpty && pRestart->load() > 0.5f && ! holding) voice->chaseTo (0.0);       // every note starts the sweep from the same place
    playTop (wasEmpty);
    publishHeld();
}

void MicrowaveProcessor::noteOff (int id)
{
    for (size_t i = 0; i < held.size(); ++i)
    {
        if (held[i].id != id) continue;
        const bool wasTop = i == held.size() - 1;
        held.erase (held.begin() + (long) i);
        if (held.empty()) voice->gateOff(); else if (wasTop) playTop (false);
        break;
    }
    publishHeld();
}

void MicrowaveProcessor::handleCommand (const Command& c)
{
    switch (c.type)
    {
        case Command::NoteOn:  noteOn (c.id, c.midi); break;
        case Command::NoteOff: noteOff (c.id); break;
        case Command::AllOff:  held.clear(); voice->gateOff(); publishHeld(); break;
        case Command::Phase:   releaseHold(); voice->chaseTo (c.a); break;
        case Command::Free:    releaseHold(); break;
        case Command::Grab:    releaseHold(); grabbed = true; vel = 0; coasting = false; voice->setRun (false); voice->chaseTo (c.a); break;
        case Command::Release: grabbed = false; vel = c.a; coasting = true; tau = 0.9; break;       // let go while moving = a flick
    }
}

// Turntable position control. Any new position value (MIDI CC, the knob, automation) lands here. With "hold" on the turntable stops
// spinning and sits where the control says; with it off the turntable is set to that angle and keeps turning from there.
double MicrowaveProcessor::positionAngle (double p) const
{
    return pOff->load() / 360.0 + (pInv->load() > 0.5f ? -1.0 : 1.0) * pSpan->load() * p;
}

void MicrowaveProcessor::positionInput (double p)
{
    if (grabbed) return;                                                // a hand on the turntable wins
    posSrc = jlimit (0.0, 1.0, p);
    if (! posLive) { posLive = true; posSm = posSrc; }                  // the first move of a gesture goes straight there; later ones are smoothed
    posIdle = 0;
    if (pHold->load() > 0.5f) holding = true;
}

void MicrowaveProcessor::releaseHold()
{
    posLive = false;
    if (! holding) return;
    holding = false; coasting = true; tau = 0.3;                        // spin up again from where it stands
}

void MicrowaveProcessor::renderSegment (float* out, int n)
{
    const float sp = pSpeed->load(), rn = pRun->load();
    if (sp != lastSpeed) { lastSpeed = sp; if (! snapVel) { coasting = true; tau = 0.12; } }       // slider moves ease in
    if (rn != lastRun)   { lastRun = rn;   if (! snapVel) { coasting = true; tau = 0.3; } if (holding) releaseHold(); }   // start and stop spin up and brake
    const double target = rn > 0.5f ? speedOf (sp) : 0.0, dt = n / sr;
    if (snapVel) { vel = target; coasting = false; snapVel = false; }

    if (posLive)
    {
        const double smooth = pSmooth->load() / 1000.0;
        const bool moving = std::abs (posSm - posSrc) > 1e-4;
        posSm = smooth < 0.0005 ? posSrc : posSm + (posSrc - posSm) * (1 - std::exp (-dt / smooth));
        if (holding || moving) voice->chaseTo (positionAngle (posSm));
        if (holding)
        {
            posIdle += dt;
            const double resume = pResume->load();
            if (resume >= 0.05 && posIdle > resume) releaseHold();
        }
    }
    if (holding) { vel = 0; coasting = false; voice->setRun (false); }
    else if (! grabbed)
    {
        if (coasting)
        {
            vel += (target - vel) * (1 - std::exp (-dt / tau));
            if (std::abs (vel - target) < 0.004 + 0.01 * std::abs (target)) { vel = target; coasting = false; }
        }
        else vel = target;
        voice->setSpeed (vel); voice->setRun (vel != 0);
    }
    voice->setVolume (pVol->load()); voice->setDistortion (pDist->load());
    voice->render (out, n);
}

void MicrowaveProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi)
{
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    buffer.clear();
    if (! voice) return;

    {   // turntable position as a plain parameter: a knob move or host automation counts as input
        const float pp = pPos->load();
        if (resyncPos.exchange (false)) { lastPosParam = pp; posSrc = posSm = pp; posLive = false; holding = false; }
        else if (pp != lastPosParam) { lastPosParam = pp; positionInput (pp); }
    }

    if (auto* p = pending.exchange (nullptr))                    // a freshly built bank is swapped in between blocks
    {
        auto* old = current; current = p; voice->setBank (p->d.data()); retire (old);
    }
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (fifo.getNumReady(), s1, n1, s2, n2);
        for (int i = 0; i < n1; ++i) handleCommand (fifoData[s1 + i]);
        for (int i = 0; i < n2; ++i) handleCommand (fifoData[s2 + i]);
        fifo.finishedRead (n1 + n2);
    }

    float* out = buffer.getWritePointer (0);
    int pos = 0;
    for (const auto meta : midi)
    {
        const int t = jlimit (0, n, meta.samplePosition);
        if (t > pos) { renderSegment (out + pos, t - pos); pos = t; }
        const auto m = meta.getMessage();
        if (m.isNoteOn())                  noteOn (1000 + m.getNoteNumber(), m.getNoteNumber());
        else if (m.isNoteOff())            noteOff (1000 + m.getNoteNumber());
        else if (m.isAllNotesOff() || m.isAllSoundOff()) handleCommand ({ Command::AllOff });
        else if (m.isController() && pMidiPos->load() > 0.5f && m.getControllerNumber() == roundToInt (pCC->load())
                 && (roundToInt (pCh->load()) == 0 || m.getChannel() == roundToInt (pCh->load())))
            positionInput (m.getControllerValue() / 127.0);
    }
    if (pos < n) renderSegment (out + pos, n - pos);
    for (int c = 1; c < buffer.getNumChannels(); ++c) buffer.copyFrom (c, 0, out, n);

    uiSpin.store (voice->getSpin()); uiVel.store (grabbed ? 0.0 : vel);
    uiPos.store (posSrc); uiHold.store (holding);
}

//==============================================================================
AudioProcessorEditor* MicrowaveProcessor::createEditor() { return new MicrowaveEditor (*this); }

// Saved state: parameters, then the object itself (so a song reopens with the same sound), then the turntable angle.
static constexpr int kStateMagic = 0x4d577331;     // 'MWs1'

void MicrowaveProcessor::getStateInformation (MemoryBlock& dest)
{
    MemoryOutputStream out (dest, false);
    out.writeInt (kStateMagic);
    std::unique_ptr<XmlElement> xml (apvts.copyState().createXml());
    out.writeString (xml ? xml->toString (XmlElement::TextFormat().singleLine()) : String());
    const auto m = getMesh();
    out.writeString (m.name); out.writeString (m.shape); out.writeByte (m.up);
    out.writeFloat ((float) uiSpin.load());
    MemoryBlock packed;
    {
        MemoryOutputStream po (packed, false);
        GZIPCompressorOutputStream gz (po, 6);
        gz.write (m.raw.data(), m.raw.size() * sizeof (float));
    }
    out.writeInt ((int) m.raw.size());
    out.writeInt ((int) packed.getSize());
    out.write (packed.getData(), packed.getSize());
}

void MicrowaveProcessor::setStateInformation (const void* data, int size)
{
    MemoryInputStream in (data, (size_t) size, false);
    if (size < 8 || in.readInt() != kStateMagic) return;
    const auto xmlText = in.readString();
    if (auto xml = parseXML (xmlText)) if (xml->hasTagName (apvts.state.getType())) apvts.replaceState (ValueTree::fromXml (*xml));
    MeshInfo m;
    m.name = in.readString(); m.shape = in.readString(); m.up = (char) in.readByte();
    in.readFloat();
    const int numFloats = in.readInt(), packedSize = in.readInt();
    if (in.isExhausted() || numFloats < 27 || numFloats > 60000000 || packedSize <= 0 || (int64) packedSize > in.getNumBytesRemaining()) return;
    MemoryBlock packed; in.readIntoMemoryBlock (packed, (ssize_t) packedSize);
    MemoryInputStream pin (packed, false);
    GZIPDecompressorInputStream gz (&pin, false, GZIPDecompressorInputStream::zlibFormat);   // GZIPCompressorOutputStream writes zlib, not gzip
    m.raw.resize ((size_t) numFloats);
    {   // the decompressor hands back what it has decoded so far, not necessarily everything asked for: keep reading until the object is whole
        auto* dst = reinterpret_cast<char*> (m.raw.data());
        const size_t need = (size_t) numFloats * sizeof (float);
        size_t got = 0;
        while (got < need)
        {
            const int n = gz.read (dst + got, (int) std::min<size_t> (need - got, 1 << 20));
            if (n <= 0) break;
            got += (size_t) n;
        }
        if (got != need) return;
    }
    if (m.up != 'x' && m.up != 'y') m.up = 'z';
    setMesh (std::move (m.raw), m.up, m.name, m.shape);
    resyncPos = true;                                                // the saved position is where it starts, not a move
    snapVel = true;                                                  // a loaded song starts at its saved speed, not easing from the old one
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MicrowaveProcessor(); }
