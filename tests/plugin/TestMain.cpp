#include <catch2/catch_session.hpp>
#include <catch2/catch_test_case_info.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <juce_events/juce_events.h>

#include <iostream>
#include <mutex>
#include <string>
#include <vector>

// Every JUCE assertion (jassert) that fires while the tests run makes the
// test program fail, even when all Catch2 checks pass. JUCE itself only
// prints a line and carries on. The test target is built with
// JUCE_LOG_ASSERTIONS=1, so the assertions are active in every build type
// and are sent to the current juce::Logger, which records them here.

namespace
{
std::mutex stateMutex;
std::string currentTestName;
std::vector<std::string> assertionFailures;

void setCurrentTestName (std::string name)
{
    const std::scoped_lock lock (stateMutex);
    currentTestName = std::move (name);
}

class AssertionRecorder final : public juce::Logger
{
public:
    void logMessage (const juce::String& message) override
    {
        std::cerr << message << std::endl;

        if (! message.startsWith ("JUCE Assertion failure"))
            return;

        const std::scoped_lock lock (stateMutex);
        auto entry = message.toStdString();
        if (! currentTestName.empty())
            entry += " (during \"" + currentTestName + "\")";
        assertionFailures.push_back (std::move (entry));
    }
};

class CurrentTestListener final : public Catch::EventListenerBase
{
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testCaseStarting (const Catch::TestCaseInfo& info) override { setCurrentTestName (info.name); }
    void testCaseEnded (const Catch::TestCaseStats&) override { setCurrentTestName ({}); }
};
} // namespace

CATCH_REGISTER_LISTENER (CurrentTestListener)

int main (int argc, char* argv[])
{
    AssertionRecorder recorder;
    juce::Logger::setCurrentLogger (&recorder);

    auto result = 0;
    {
        // JUCE needs its message manager for editors and for some processor code.
        const juce::ScopedJuceInitialiser_GUI juceInitialiser;
        result = Catch::Session().run (argc, argv);
    }

    juce::Logger::setCurrentLogger (nullptr);

    const std::scoped_lock lock (stateMutex);
    if (! assertionFailures.empty())
    {
        std::cerr << "JUCE assertions failed during the tests: " << assertionFailures.size() << '\n';
        for (const auto& failure : assertionFailures)
            std::cerr << "  " << failure << '\n';
        return 1;
    }

    return result;
}
