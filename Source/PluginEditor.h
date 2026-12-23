#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

// The plugin's face is the microwave web page, hosted in the system web view. It only displays and controls:
// every sound is made by the processor, so closing this window never changes what you hear.
class MicrowaveEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MicrowaveEditor (MicrowaveProcessor&);
    ~MicrowaveEditor() override;
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    void onMessage (const juce::var&);
    void emit (juce::DynamicObject::Ptr);
    void sendHello();
    void sendParams (bool force, juce::DynamicObject& into);
    std::optional<juce::WebBrowserComponent::Resource> provide (const juce::String& path);

    MicrowaveProcessor& proc;
    std::unique_ptr<juce::WebBrowserComponent> web;
    juce::StringArray ids { "speed", "volume", "distort", "legato", "run", "restart",
                            "position", "midiPos", "posCC", "posCh", "posHold", "posInvert", "posSmooth", "posSpan", "posOffset", "posResume" };
    float lastSent[16] = {};
    bool haveSent[16] = {};
    int lastMeshSerial = -1;
    bool grabbing = false, pageReady = false;
    std::shared_ptr<juce::FileChooser> chooser;
    void openFile();
    void exportWavetable();
    void loadFile (const juce::File&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MicrowaveEditor)
};
