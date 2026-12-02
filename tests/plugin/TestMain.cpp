#include <catch2/catch_session.hpp>

#include <juce_events/juce_events.h>

int main (int argc, char* argv[])
{
    // JUCE needs its message manager for editors and for some processor code.
    const juce::ScopedJuceInitialiser_GUI juceInitialiser;

    return Catch::Session().run (argc, argv);
}
