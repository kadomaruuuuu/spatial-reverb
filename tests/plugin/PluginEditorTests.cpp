#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestEnvironment.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using spatial::plugin::SpatialReverbEditor;
using spatial::plugin::SpatialReverbProcessor;

namespace
{
// Deletes the editor the way a plugin host does: the host tells the
// processor first, then deletes the editor.
void deleteEditor (SpatialReverbProcessor& processor, std::unique_ptr<juce::AudioProcessorEditor>& editor)
{
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}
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

    // Painting into an image must not fail.
    const auto image = editor->createComponentSnapshot (editor->getLocalBounds());
    CHECK (image.isValid());

    deleteEditor (processor, editor);
    CHECK (processor.getActiveEditor() == nullptr);
}

TEST_CASE ("The editor can be shown in a window", "[plugin][editor][gui]")
{
    SPATIAL_REQUIRE_DISPLAY();

    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);

    editor->addToDesktop (juce::ComponentPeer::windowHasTitleBar);
    editor->setVisible (true);
    CHECK (editor->isOnDesktop());
    CHECK (editor->getPeer() != nullptr);

    editor->removeFromDesktop();
    deleteEditor (processor, editor);
}
