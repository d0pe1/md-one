// SPDX-License-Identifier: GPL-3.0-only
//
// See Fm1BankPage.h for what a bank page is and why it is its own tab.

#include "Fm1BankPage.h"
#include "Fm1LookAndFeel.h"

using namespace juce;

namespace fm1
{

namespace
{
// The commit policies, in the order LOAD_BEGIN's third byte spells them.
// Kept beside the combo that offers them so the two cannot drift.
const char* const kCommitNames[] = { "Immediate", "Next beat", "Next bar",
                                     "Next 2 bars", "Next 4 bars" };
constexpr int kRowHeight = 24;
} // namespace

BankPage::BankPage (Fm1BridgeProcessor& p) : proc (p)
{
    list.setModel (this);
    list.setRowHeight (kRowHeight);
    list.setColour (ListBox::backgroundColourId, colour::bgPage);
    list.setOutlineThickness (0);
    addAndMakeVisible (list);

    nameBox.setText (String (proc.bank().name()), false);
    nameBox.setTooltip ("What to call this bank. It travels with the song and "
                        "with a saved .mdbank file.");
    nameBox.onTextChange = [this]
    { proc.bank().setName (nameBox.getText().toStdString()); };
    addAndMakeVisible (nameBox);

    recallBtn.setButtonText ("Recall");
    recallBtn.setTooltip (
        "Send the selected slot to the instrument now, exactly as a program "
        "change for that slot would.\n\n"
        "It obeys the commit setting beside it, so with Next bar the patch "
        "is held until the bar line just as it would be on stage. This is "
        "the same code a program change runs: if this works, the pedal "
        "works, and if this says the slot is empty, so will the pedal.");
    recallBtn.onClick = [this] { recallSelected(); };
    addAndMakeVisible (recallBtn);

    fillBtn.setButtonText ("Fill from library");
    fillBtn.setTooltip ("Put the library's patches into the empty slots, in the "
                        "order the library is showing them.\n\n"
                        "Filled slots are left alone -- this adds, it never "
                        "rearranges what you have already put in order.");
    fillBtn.onClick = [this] { fillFromLibrary(); };
    addAndMakeVisible (fillBtn);

    clearBtn.setButtonText ("Clear all");
    clearBtn.onClick = [this] { clearAll(); };
    clearBtn.setTooltip ("Empty every slot. The patches themselves are not "
                         "touched -- a bank holds names, not sounds.");
    addAndMakeVisible (clearBtn);

    saveBtn.setButtonText ("Save...");
    saveBtn.setTooltip ("Write this bank to a .mdbank file.\n\n"
                        "You do not need to: the bank is already saved inside "
                        "the song. A file is for carrying one set between "
                        "songs or between machines.");
    saveBtn.onClick = [this] { saveBank(); };
    addAndMakeVisible (saveBtn);

    loadBtn.setButtonText ("Load...");
    loadBtn.setTooltip ("Replace this bank with one from a .mdbank file.");
    loadBtn.onClick = [this] { loadBank(); };
    addAndMakeVisible (loadBtn);

    upBtn.setButtonText ("Move up");
    upBtn.setTooltip ("Move the selected slot one place earlier. Everything "
                      "between shuffles down -- it is not a swap, because "
                      "dragging a row past another should not scatter an "
                      "order you have just arranged.");
    upBtn.onClick = [this] { moveSelected (-1); };
    addAndMakeVisible (upBtn);

    downBtn.setButtonText ("Move down");
    downBtn.setTooltip ("Move the selected slot one place later.");
    downBtn.onClick = [this] { moveSelected (1); };
    addAndMakeVisible (downBtn);

    for (int i = 0; i < numElementsInArray (kCommitNames); ++i)
        commitBox.addItem (kCommitNames[i], i + 1);
    commitBox.setSelectedId (proc.commitQuantize() + 1, dontSendNotification);
    commitBox.setTooltip (
        "WHEN a program change takes effect.\n\n"
        "Next bar is the default and is what a live set wants: the patch is "
        "held until the bar line, so it lands in time however late the "
        "program change itself arrived.\n\n"
        "Immediate applies it the moment it arrives, which is right for "
        "auditioning and wrong on stage.");
    commitBox.onChange = [this]
    { proc.setCommitQuantize (commitBox.getSelectedId() - 1); };
    addAndMakeVisible (commitBox);

    countLabel.setFont (monoFont (11.0f));
    countLabel.setColour (Label::textColourId, colour::textDim);
    addAndMakeVisible (countLabel);

    hintLabel.setFont (captionFont());
    hintLabel.setColour (Label::textColourId, colour::textSecondary);
    hintLabel.setText ("Double-click a slot to put a patch in it. "
                       "Select one and press Recall to send it by hand.",
                       dontSendNotification);
    addAndMakeVisible (hintLabel);

    rebuildCount();
}

void BankPage::resized()
{
    auto r = getLocalBounds().reduced (10);

    auto top = r.removeFromTop (26);
    nameBox.setBounds (top.removeFromLeft (190));
    top.removeFromLeft (8);
    commitBox.setBounds (top.removeFromLeft (130));
    top.removeFromLeft (8);
    countLabel.setBounds (top.removeFromRight (120));

    r.removeFromTop (8);
    auto bar = r.removeFromTop (26);
    recallBtn.setBounds (bar.removeFromLeft (80));  bar.removeFromLeft (14);
    fillBtn .setBounds (bar.removeFromLeft (120));  bar.removeFromLeft (6);
    clearBtn.setBounds (bar.removeFromLeft (80));   bar.removeFromLeft (6);
    upBtn   .setBounds (bar.removeFromLeft (80));   bar.removeFromLeft (6);
    downBtn .setBounds (bar.removeFromLeft (90));   bar.removeFromLeft (14);
    saveBtn .setBounds (bar.removeFromLeft (80));   bar.removeFromLeft (6);
    loadBtn .setBounds (bar.removeFromLeft (80));

    r.removeFromTop (6);
    hintLabel.setBounds (r.removeFromTop (18));
    r.removeFromTop (4);
    list.setBounds (r);
}

void BankPage::paint (Graphics& g) { g.fillAll (colour::bgPage); }

// --- the list ---------------------------------------------------------------

int BankPage::getNumRows() { return Bank::kSlots; }

bool BankPage::missing (int row) const
{
    const auto n = proc.bank().fileNameFor (row);
    if (n.empty())
        return false;
    return ! proc.librarian().folder().getChildFile (String (n)).existsAsFile();
}

void BankPage::paintListBoxItem (int row, Graphics& g, int width, int height,
                                 bool rowIsSelected)
{
    if (row < 0 || row >= Bank::kSlots)
        return;

    const auto name = proc.bank().slot (row);
    const bool live = (row == shownProgram);

    if (rowIsSelected)
        g.fillAll (colour::accent.withAlpha (0.18f));
    else if (live)
        g.fillAll (colour::deviceAccent.withAlpha (0.10f));
    else if ((row & 1) != 0)
        g.fillAll (Colours::white.withAlpha (0.015f));

    // THE LIVE SLOT IS MARKED ON THE LEFT EDGE, not by colouring the text.
    // Provenance is its own thing in this window (Fm1LookAndFeel §8.3): this
    // row is where the INSTRUMENT is, which is not the same as where the
    // selection is, and the two have to be legible at once.
    if (live)
    {
        g.setColour (colour::deviceAccent);
        g.fillRect (0, 0, 3, height);
    }

    g.setFont (monoFont (11.0f));
    g.setColour (name.empty() ? colour::textDim : colour::textSecondary);
    g.drawText (String (row).paddedLeft ('0', 3), 10, 0, 34, height,
                Justification::centredLeft);

    g.setFont (captionFont());
    if (name.empty())
    {
        g.setColour (colour::textDim);
        g.drawText ("--", 50, 0, width - 60, height, Justification::centredLeft);
        return;
    }

    const bool gone = missing (row);
    g.setColour (gone ? colour::inFlight : colour::textPrimary);
    g.drawText (String (name), 50, 0, width - 160, height,
                Justification::centredLeft);

    if (gone)
    {
        // NAMED IN THE ROW, not at the moment of use. A bank that only tells
        // you a patch is gone when a program change asks for it tells you on
        // stage, with no screen and no time.
        g.setFont (monoFont (10.0f));
        g.drawText ("not in library", width - 110, 0, 100, height,
                    Justification::centredRight);
    }
}

void BankPage::listBoxItemClicked (int row, const MouseEvent& e)
{
    selected = row;
    if (e.mods.isPopupMenu())
        showSlotMenu (row);
}

void BankPage::listBoxItemDoubleClicked (int row, const MouseEvent&)
{
    selected = row;
    assign (row);
}

// --- actions ----------------------------------------------------------------

void BankPage::assign (int row)
{
    const auto& items = proc.librarian().items();
    PopupMenu m;

    if (items.isEmpty())
    {
        m.addItem (1, "the library is empty", false, false);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (list));
        return;
    }

    if (! proc.bank().slot (row).empty())
        m.addItem (1, "Clear slot " + String (row));
    m.addSeparator();

    for (int i = 0; i < items.size(); ++i)
        m.addItem (i + 2, items.getReference (i).name);

    m.showMenuAsync (
        PopupMenu::Options().withTargetComponent (list),
        [this, row] (int r)
        {
            if (r == 0)
                return;
            if (r == 1)
                proc.bank().clearSlot (row);
            else
            {
                const auto& it = proc.librarian().items();
                const int i = r - 2;
                if (i >= 0 && i < it.size())
                    proc.bank().setSlot (row, it.getReference (i).name.toStdString());
            }
            rebuildCount();
            list.repaintRow (row);
        });
}

void BankPage::showSlotMenu (int row)
{
    PopupMenu m;
    m.addItem (5, "Recall this slot now", ! proc.bank().slot (row).empty());
    m.addSeparator();
    m.addItem (1, "Put a patch here...");
    m.addItem (2, "Clear this slot", ! proc.bank().slot (row).empty());
    m.addSeparator();
    m.addItem (3, "Move up", row > 0 && ! proc.bank().slot (row).empty());
    m.addItem (4, "Move down",
               row < Bank::kSlots - 1 && ! proc.bank().slot (row).empty());

    m.showMenuAsync (PopupMenu::Options().withTargetComponent (list),
                     [this, row] (int r)
                     {
                         switch (r)
                         {
                             case 1: assign (row); break;
                             case 2: proc.bank().clearSlot (row);
                                     rebuildCount();
                                     list.repaintRow (row);
                                     break;
                             case 3: selected = row; moveSelected (-1); break;
                             case 4: selected = row; moveSelected (1);  break;
                             case 5: selected = row;
                                     list.selectRow (row);
                                     recallSelected();
                                     break;
                             default: break;
                         }
                     });
}

// RECALL, BY HAND. Everything below the first two lines belongs to the
// processor, deliberately: this does not read a patch, does not check a
// magic and does not choose a commit policy. It names a slot, the same way
// the instrument does when a pedal is pressed.
//
// IT REFUSES TO GUESS WHICH SLOT. With nothing selected there is no obvious
// answer -- slot 0 is as arbitrary as the last one touched -- and sending
// the wrong patch to a running instrument is worse than sending none. So it
// says what to do instead, in the log, where every other answer to a
// program change already goes.
void BankPage::recallSelected()
{
    if (selected < 0 || selected >= Bank::kSlots)
    {
        proc.bridge().log ("bank: no slot is selected -- click a row first, "
                           "then press Recall.");
        return;
    }

    proc.bridge().log ("bank: recalling slot " + String (selected)
                       + " by hand, as program " + String (selected));
    proc.recallProgram (selected);
}

void BankPage::fillFromLibrary()
{
    // ADDS, NEVER REARRANGES. Filling around slots somebody has already put
    // in order is the only behaviour that is safe to press twice.
    const auto& items = proc.librarian().items();
    int placed = 0;
    for (int i = 0; i < items.size(); ++i)
    {
        const int slot = proc.bank().firstEmpty();
        if (slot < 0)
            break;                        // all 128 full; nothing to say about it
        proc.bank().setSlot (slot, items.getReference (i).name.toStdString());
        ++placed;
    }
    rebuildCount();
    list.updateContent();
    list.repaint();
    proc.bridge().log ("bank: filled " + String (placed) + " slot"
                       + (placed == 1 ? "" : "s") + " from the library");
}

void BankPage::clearAll()
{
    for (int i = 0; i < Bank::kSlots; ++i)
        proc.bank().clearSlot (i);
    rebuildCount();
    list.repaint();
}

void BankPage::moveSelected (int delta)
{
    const int from = selected;
    const int to = from + delta;
    if (from < 0 || from >= Bank::kSlots || to < 0 || to >= Bank::kSlots)
        return;
    proc.bank().move (from, to);
    selected = to;
    list.selectRow (to);
    list.repaint();
}

void BankPage::saveBank()
{
    chooser = std::make_unique<FileChooser> (
        "Save this bank",
        proc.librarian().folder().getChildFile (String (proc.bank().name())
                                                + Bank::extension()),
        String ("*") + Bank::extension());

    chooser->launchAsync (FileBrowserComponent::saveMode
                              | FileBrowserComponent::canSelectFiles
                              | FileBrowserComponent::warnAboutOverwriting,
                          [this] (const FileChooser& fc)
                          {
                              const auto f = fc.getResult();
                              if (f == File())
                                  return;
                              // The SAME text the song carries, so a bank in a
                              // file and a bank in a set cannot become two
                              // formats. See Fm1Bank.h.
                              if (! f.replaceWithText (String (proc.bank().toText())))
                                  proc.bridge().log ("bank: could not write "
                                                     + f.getFullPathName());
                              else
                                  proc.bridge().log ("bank: saved to "
                                                     + f.getFullPathName());
                          });
}

void BankPage::loadBank()
{
    chooser = std::make_unique<FileChooser> (
        "Load a bank", proc.librarian().folder(),
        String ("*") + Bank::extension());

    chooser->launchAsync (FileBrowserComponent::openMode
                              | FileBrowserComponent::canSelectFiles,
                          [this] (const FileChooser& fc)
                          {
                              const auto f = fc.getResult();
                              if (f == File() || ! f.existsAsFile())
                                  return;
                              // THE BANK IS KEPT IF THE FILE IS NOT ONE.
                              // fromText replaces the map whatever it found
                              // and reports only whether anything was
                              // UNDERSTOOD -- which is the right contract for
                              // a pure model, and the wrong outcome here:
                              // picking the wrong file in a browser would
                              // silently empty a bank somebody had just put in
                              // order, with no undo and possibly mid-set. So
                              // the old text is held and put back.
                              const auto before = proc.bank().toText();
                              const auto text = f.loadFileAsString();
                              if (! proc.bank().fromText (text.toStdString()))
                              {
                                  proc.bank().fromText (before);
                                  proc.bridge().log (
                                      "bank: nothing in " + f.getFileName()
                                      + " was a slot -- it is not a bank file."
                                        " The bank is unchanged.");
                              }
                              else
                                  proc.bridge().log ("bank: loaded "
                                                     + f.getFileName());
                              nameBox.setText (String (proc.bank().name()), false);
                              rebuildCount();
                              list.repaint();
                          });
}

void BankPage::rebuildCount()
{
    const int n = proc.bank().filled();
    countLabel.setText (String (n) + " / " + String (Bank::kSlots),
                        dontSendNotification);
    shownFilled = n;
}

void BankPage::refresh()
{
    // REPAINT ONLY WHEN SOMETHING MOVED. 128 rows on every timer tick, beside
    // a window that is animating modulation dots, is how a UI starts dropping
    // the hand turning a knob.
    const int prog = proc.lastProgram();
    if (prog != shownProgram)
    {
        const int was = shownProgram;
        shownProgram = prog;
        if (was >= 0)
            list.repaintRow (was);
        if (prog >= 0)
        {
            list.repaintRow (prog);
            list.scrollToEnsureRowIsOnscreen (prog);
        }
    }

    if (proc.bank().filled() != shownFilled)
    {
        rebuildCount();
        list.repaint();
    }
}

} // namespace fm1
