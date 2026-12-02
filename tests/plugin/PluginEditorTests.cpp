#include "DisplayConnection.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

using spatial::plugin::SpatialReverbEditor;
using spatial::plugin::SpatialReverbProcessor;
using spatial::test::DisplayConnection;

namespace
{
// Deletes the editor the way a plugin host does: the host tells the
// processor first, then deletes the editor.
void deleteEditor (SpatialReverbProcessor& processor, std::unique_ptr<juce::AudioProcessorEditor>& editor)
{
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

// Runs JUCE's message loop until the condition holds or the time is up.
bool runMessageLoopUntil (const std::function<bool()>& condition, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;

    while (! condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;

        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    }

    return true;
}

// A small child component that counts how often JUCE paints it.
class PaintProbe final : public juce::Component
{
public:
    void paint (juce::Graphics&) override { ++paintCount; }

    std::atomic<int> paintCount { 0 };
};
} // namespace

TEST_CASE ("The editor opens with the default size and resize limits", "[plugin][editor]")
{
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    CHECK (processor.getActiveEditor() == editor.get());

    CHECK (editor->getWidth() == SpatialReverbEditor::defaultWidth);
    CHECK (editor->getHeight() == SpatialReverbEditor::defaultHeight);
    CHECK (editor->isResizable());

    const auto* constrainer = editor->getConstrainer();
    REQUIRE (constrainer != nullptr);
    CHECK (constrainer->getMinimumWidth() == SpatialReverbEditor::minimumWidth);
    CHECK (constrainer->getMinimumHeight() == SpatialReverbEditor::minimumHeight);

    // A host resize goes through the constrainer and cannot go below the minimum.
    editor->setBoundsConstrained ({ 0, 0, 100, 100 });
    CHECK (editor->getWidth() == SpatialReverbEditor::minimumWidth);
    CHECK (editor->getHeight() == SpatialReverbEditor::minimumHeight);

    // Painting into an image must not fail. This does not need a display.
    const auto image = editor->createComponentSnapshot (editor->getLocalBounds());
    CHECK (image.isValid());

    deleteEditor (processor, editor);
    CHECK (processor.getActiveEditor() == nullptr);
}

// Opens the editor in a real window. Without DISPLAY the test is skipped,
// unless SPATIAL_REQUIRE_DISPLAY=1 (set in CI), which makes it fail. With a
// DISPLAY that cannot be reached it fails: a window test must never pass
// without a window. The window counts as shown only when the X server
// itself reports it as viewable and JUCE has painted the editor.
TEST_CASE ("The editor can be shown in a window", "[plugin][editor][gui]")
{
    const DisplayConnection display;
    INFO (display.describe());

    if (display.state() == DisplayConnection::State::notConfigured)
    {
        if (DisplayConnection::isRequired())
            // Kept short: Catch2 wraps longer messages, and ctest matches this text.
            FAIL ("SPATIAL_REQUIRE_DISPLAY=1, but DISPLAY is not set");

        SKIP ("no display (DISPLAY is not set)");
    }

    REQUIRE (display.state() == DisplayConnection::State::connected);

    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);

    PaintProbe probe;
    editor->addAndMakeVisible (probe);
    probe.setBounds (0, 0, 16, 16);

    // The window is created hidden first, so that the check below can be
    // seen to tell a hidden window from a shown one.
    editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);

    auto* peer = editor->getPeer();
    REQUIRE (peer != nullptr);
    const auto windowId = reinterpret_cast<std::uintptr_t> (peer->getNativeHandle());
    REQUIRE (windowId != 0);

    if constexpr (DisplayConnection::canCheckWindows())
        CHECK_FALSE (display.windowIsViewable (windowId));

    editor->setVisible (true);

    if constexpr (DisplayConnection::canCheckWindows())
    {
        const auto viewable = runMessageLoopUntil ([&] { return display.windowIsViewable (windowId); },
                                                   std::chrono::seconds (5));
        CHECK (viewable);
    }
    else
    {
        // No independent check on this platform (see docs/known-limitations.md).
        CHECK (editor->isShowing());
    }

    const auto painted = runMessageLoopUntil ([&] { return probe.paintCount.load() > 0; },
                                              std::chrono::seconds (5));
    CHECK (painted);

    editor->setVisible (false);

    if constexpr (DisplayConnection::canCheckWindows())
    {
        const auto hidden = runMessageLoopUntil ([&] { return ! display.windowIsViewable (windowId); },
                                                 std::chrono::seconds (5));
        CHECK (hidden);
    }

    editor->removeFromDesktop();
    editor->removeChildComponent (&probe);
    deleteEditor (processor, editor);
}

// Not run by default (hidden tag). ctest runs it on its own to check that a
// JUCE assertion makes the test program fail (see TestMain.cpp).
TEST_CASE ("A JUCE assertion fails the test program", "[.][assertion-self-test]")
{
    jassertfalse;
    SUCCEED ("the assertion above must still fail the program");
}
