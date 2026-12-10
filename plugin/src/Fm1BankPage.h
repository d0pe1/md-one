// SPDX-License-Identifier: GPL-3.0-only
//
// THE BANK, ON SCREEN. 128 slots, and the one place a program number becomes
// a patch.
//
// WHY THIS EXISTS AT ALL. fm1::Bank shipped as a model with no interface,
// which made the whole program-change path dead on arrival: every slot was
// empty, every program change found nothing, and the plugin correctly
// reported "slot is empty -- nothing sent" forever. A map nobody can fill is
// not a feature. This is the filling.
//
// IT IS A TAB BESIDE THE LIBRARY, not a panel inside it. A slot names a patch
// in the librarian's folder, so the two are related -- but the library is a
// place you browse and the bank is a place you ARRANGE, and the library's
// toolbar is already full. Side by side on the bar they read as what they
// are: the patches, then the order they answer to.
//
// WHAT IT DELIBERATELY DOES NOT DO. It does not copy patch bytes anywhere.
// Assigning a slot writes a NAME, exactly as Fm1Bank.h argues it must, so the
// library stays the one place a patch lives. The cost is visible here rather
// than hidden: a slot whose patch has been renamed shows as missing, in the
// row, before a program change ever asks for it at a moment when nobody can
// look at a screen.

#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace fm1
{

class BankPage : public juce::Component,
                 private juce::ListBoxModel
{
public:
    explicit BankPage (Fm1BridgeProcessor& p);

    void resized() override;
    void paint (juce::Graphics&) override;

    /// Called on the editor's timer. Repaints only when something moved --
    /// this list is 128 rows and the window has knobs to animate.
    void refresh();

private:
    // --- ListBoxModel --------------------------------------------------------

    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height,
                           bool rowIsSelected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;

    // --- actions -------------------------------------------------------------

    void showSlotMenu (int row);
    void assign (int row);

    /// Send the selected slot now, down the program-change path itself.
    /// Without this the bank can only be tested by a DAW that is already
    /// sending program changes -- which is the thing being tested.
    void recallSelected();

    void fillFromLibrary();
    void clearAll();
    void saveBank();
    void loadBank();
    void moveSelected (int delta);
    void rebuildCount();

    /// True when the slot names a patch the librarian cannot currently find.
    bool missing (int row) const;

    Fm1BridgeProcessor& proc;

    juce::ListBox list;
    juce::TextEditor nameBox;
    juce::TextButton recallBtn, fillBtn, clearBtn, saveBtn, loadBtn, upBtn, downBtn;
    juce::ComboBox commitBox;
    juce::Label countLabel, hintLabel;

    int selected = -1;
    int shownProgram = -1;       // the slot the instrument last asked for
    int shownFilled  = -1;       // so refresh can tell when to repaint

    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BankPage)
};

} // namespace fm1
