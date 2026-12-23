// Opens the real editor (and its web view) in a window, drives the processor, then screenshots the screen via ImageMagick's `import`.
#include "PluginEditor.h"
using namespace juce;

class TestApp : public JUCEApplication, private Timer
{
public:
    const String getApplicationName() override { return "editor_test"; }
    const String getApplicationVersion() override { return "1"; }
    void initialise (const String&) override
    {
        proc = std::make_unique<MicrowaveProcessor>();
        proc->setPlayConfigDetails (0, 2, 48000, 256); proc->prepareToPlay (48000, 256);
        auto set = [this] (const char* id, float real) { auto* p = proc->apvts.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (real)); };
        set ("speed", -0.5f); set ("distort", 0.9f); set ("volume", 0.4f); set ("run", 0.f);       // none of these are the page's defaults
        win = std::make_unique<DocumentWindow> ("Microwave", Colours::black, DocumentWindow::closeButton);
        win->setUsingNativeTitleBar (false); win->setContentOwned (proc->createEditor(), true);
        win->setTopLeftPosition (0, 0); win->setVisible (true);
        startTimer (500);
    }
    void shutdown() override { stopTimer(); win.reset(); proc.reset(); }
    void timerCallback() override
    {
        ++tick;
        MidiBuffer none; AudioBuffer<float> buf (2, 256);
        for (int i = 0; i < 8; ++i) { buf.clear(); proc->processBlock (buf, none); }                  // the audio thread would be doing this
        if (tick == 11) { MidiBuffer cc; cc.addEvent (MidiMessage::controllerEvent (1, 1, 80), 0); AudioBuffer<float> b (2, 256); b.clear(); proc->processBlock (b, cc); }   // mod wheel: parks the turntable
        if (tick == 8) proc->pushCommand ({ MicrowaveProcessor::Command::NoteOn, 7, 48, 0 });          // C3 from "MIDI"
        if (tick == 14)
        {
            std::printf ("snapshot at tick %d\n", tick); std::fflush (stdout);
            const int rc = std::system ("import -window root /tmp/editor_shot.png");
            std::printf ("import rc %d\n", rc); quit();
        }
    }
private:
    std::unique_ptr<MicrowaveProcessor> proc; std::unique_ptr<DocumentWindow> win; int tick = 0;
};
START_JUCE_APPLICATION (TestApp)
