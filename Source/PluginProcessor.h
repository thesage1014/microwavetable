#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "Engine.h"

//==============================================================================
// Everything audible lives here, so the sound is the same with the editor open, closed, or never created.
class MicrowaveProcessor : public juce::AudioProcessor, private juce::Thread
{
public:
    MicrowaveProcessor();
    ~MicrowaveProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Micro-wavetable"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.2; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //==============================================================================
    // Turntable speed in revolutions per second for the speed fader (-1..1): fine near the middle, +-5 at the ends.
    static double speedOf (double s)
    {
        const double v = (s < 0 ? -1.0 : 1.0) * 5.0 * std::pow (std::abs (s), 3.0);
        return std::abs (v) < 0.005 ? 0.0 : v;
    }

    juce::AudioProcessorValueTreeState apvts;
    std::shared_ptr<void> keepWarm;                 // editor's helper that keeps the system web view warm between window openings (message thread)

    // ---- the editor's side of things (message thread) ----
    struct MeshInfo { std::vector<float> raw; char up = 'z'; juce::String name = "BUNNY", shape = "bunny"; };
    void setMesh (std::vector<float> raw, char up, const juce::String& name, const juce::String& shape);
    MeshInfo getMesh() const { const juce::ScopedLock sl (meshLock); return mesh; }

    struct Command { enum Type { NoteOn, NoteOff, Phase, Grab, Release, AllOff, Free } type = AllOff; int id = 0, midi = 0; double a = 0; };
    void pushCommand (const Command& c);

    // read by the editor (any thread)
    std::atomic<double> uiSpin { 0.0 }, uiVel { 0.0 };
    std::atomic<uint64_t> heldLo { 0 }, heldHi { 0 };
    std::atomic<int> topNote { -1 };               // the note currently sounding (last note wins), or -1
    std::atomic<float> scanProgress { -1.f };      // -1 idle, 0..1 building
    std::atomic<int> scanResult { 0 };             // 0 none yet, 1 ok, 2 laser saw nothing
    std::atomic<double> uiPos { 0.0 };             // turntable position control, 0..1 (from the knob, host automation or MIDI)
    std::atomic<bool> uiHold { false };            // the turntable is being held at that position (not spinning)
    std::atomic<int> meshSerial { 0 };             // bumps whenever a new object is loaded (including from saved state)

    // The scanned wavetable as one cycle per frame (FRAMES x TABLE_SIZE samples), for exporting. False while a scan is running.
    bool getExportTable (std::vector<float>& out) const;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

private:
    struct BankData { std::vector<float> d; };
    void run() override;                            // bank builder thread
    void startBuild();
    void retire (BankData* old);
    void collectRetired();

    // audio thread
    void handleCommand (const Command&);
    void noteOn (int id, int midi);
    void noteOff (int id);
    void playTop (bool forceRetrig);
    void renderSegment (float* out, int n);
    void publishHeld();
    void positionInput (double p);                 // a new value for turntable position: from a MIDI CC, the knob or automation
    void releaseHold();
    double positionAngle (double p) const;

    std::unique_ptr<mw::Voice> voice;
    double sr = 48000;
    std::atomic<BankData*> pending { nullptr };
    BankData* current = nullptr;
    std::atomic<BankData*> retired[8] {};

    struct Held { int id, midi; };
    std::vector<Held> held;
    double vel = 0, tau = 0.9; bool coasting = false, grabbed = false; std::atomic<bool> snapVel { true };
    float lastSpeed = 0, lastRun = 1;
    // turntable position control
    double posSrc = 0, posSm = 0, posIdle = 0; float lastPosParam = 0;
    bool posLive = false, holding = false;
    std::atomic<bool> resyncPos { true };

    juce::AbstractFifo fifo { 512 };
    Command fifoData[512];
    juce::CriticalSection fifoLock;                 // producers only (message thread / editor), never the audio thread

    std::atomic<float> *pSpeed, *pVol, *pDist, *pLegato, *pRun, *pRestart,
        *pPos, *pMidiPos, *pCC, *pCh, *pHold, *pInv, *pSmooth, *pSpan, *pOff, *pResume;

    // mesh + builder
    mutable juce::CriticalSection exportLock;
    std::vector<float> exportTable;
    juce::CriticalSection meshLock;
    MeshInfo mesh;
    juce::CriticalSection jobLock;
    std::vector<float> jobRaw; char jobUp = 'z'; std::atomic<int> jobSerial { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MicrowaveProcessor)
};
