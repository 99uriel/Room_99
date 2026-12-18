#include "MainComponent.h"
#include "BuildPaths.h"

class Room99Application  : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override       { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override    { return JUCE_APPLICATION_VERSION_STRING; }
    // VST3 scanning runs in a second copy of this exe (so a crashing plugin can't take the app down),
    // which needs more than one instance to be allowed.
    bool moreThanOneInstanceAllowed() override             { return true; }

    void initialise (const juce::String& commandLine) override
    {
        if (te::PluginManager::startChildProcessPluginScan (commandLine))
            return;

        // Everything the engine reports (audio device errors included) goes to .datos/room99.log.
        // One file, trimmed to its last 256 KB at each start.
        logger = std::make_unique<juce::FileLogger> (juce::File (ROOM99_DATA_DIR).getChildFile ("room99.log"),
                                                     "Room 99 " JUCE_APPLICATION_VERSION_STRING, 256 * 1024);
        juce::Logger::setCurrentLogger (logger.get());

        mainWindow = std::make_unique<MainWindow>();
    }

    void shutdown() override
    {
        mainWindow = nullptr;
        juce::Logger::setCurrentLogger (nullptr);
        logger = nullptr;
    }

    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
            if (auto* content = dynamic_cast<MainComponent*> (mainWindow->getContentComponent()))
                if (! content->canQuit())
                    return;

        quit();
    }

private:
    class MainWindow  : public juce::DocumentWindow
    {
    public:
        MainWindow()
            : DocumentWindow ("Room 99", juce::Colour (0xff08080a), DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), false);
            setResizable (true, true);
            setResizeLimits (1100, 700, 8000, 6000);
            centreWithSize (1440, 900);
            setVisible (true);
        }

        void closeButtonPressed() override
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

    std::unique_ptr<juce::FileLogger> logger;
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (Room99Application)
