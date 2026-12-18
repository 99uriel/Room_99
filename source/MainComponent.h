#pragma once

#include "Session.h"

/**
    The whole window: a WebView2 showing ui/index.html, wired to the Session
    through the native functions and events listed in docs/CONTRATO.md.
*/
class MainComponent  : public juce::Component
{
public:
    MainComponent();
    ~MainComponent() override;

    void resized() override;

    /** False (and tells the user why) while something must finish first, like an export. */
    bool canQuit();

private:
    using Browser = juce::WebBrowserComponent;

    const juce::Identifier tickEvent { "tick" };
    juce::File uiFolder;
    std::unique_ptr<Session> session;
    std::unique_ptr<Browser> browser;

    Browser::Options createBrowserOptions();
    std::optional<Browser::Resource> getResource (const juce::String& url) const;
    void emitToUi (const juce::Identifier& eventId, const juce::var& payload);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
