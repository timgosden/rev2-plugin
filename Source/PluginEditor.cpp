#include "PluginEditor.h"
#include "Version.h"
#include "Rev2Variations.h"

using namespace Rev2Colours;

// A button that keeps the keyboard after a click is pressed again by Enter, so Enter in
// Logic would step to another patch. Buttons here never take the keyboard.
static void stopButtonsTakingKeys (juce::Component& c)
{
    if (dynamic_cast<juce::Button*> (&c) != nullptr)
    {
        c.setWantsKeyboardFocus (false);
        c.setMouseClickGrabsKeyboardFocus (false);
    }
    for (auto* child : c.getChildren())
        stopButtonsTakingKeys (*child);
}


//==============================================================================
// One knob, LED switch or selector, bound to a Rev2 parameter. The id can hold
// {l} (selected LFO) or {m} (selected mod slot), so one set of controls edits
// whichever slot is picked, as on the synth.
class PanelControl : public juce::Component
{
public:
    PanelControl (Rev2Panel& p, const juce::String& idToUse)
        : panel (p), idTemplate (idToUse)
    {
        // The kind of control comes from the parameter it is named for. The effect's first knob can stand
        // for a synced delay's note value, a list, but it is a knob all the same.
        auto* d = Rev2Params::find (panel.resolve (idTemplate));
        jassert (d != nullptr);
        label = d->label;

        if (d->display == Rev2Params::Display::OnOff)
        {
            kind = Kind::led;
            led.setButtonText (juce::String (label).toUpperCase());
            led.onClick = [this] { changed (led.getToggleState() ? 1 : 0); };
            addAndMakeVisible (led);
        }
        else if (d->display == Rev2Params::Display::Choice)
        {
            kind = Kind::choice;
            combo.onChange = [this] { if (! updating) changed (combo.getSelectedItemIndex()); };
            addAndMakeVisible (combo);
        }
        else
        {
            kind = Kind::knob;
            slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
            slider.setMouseDragSensitivity (220);
            slider.setVelocityBasedMode (false);
            slider.onValueChange = [this] { if (! updating) changed ((int) slider.getValue()); };
            addAndMakeVisible (slider);
        }
        led.onContext = slider.onContext = combo.onContext = [this]
        {
            if (auto* dd = def())
                panel.showMapMenu (Rev2LinkProcessor::midiTargetFor (*dd, panel.layer), *this);
        };
        refresh();
    }

    const Rev2Params::Def* def() const
    {
        // A synced delay's time knob picks a note value, which the Rev2 keeps apart from Param 1.
        if (idTemplate == "fxp1")
            if (auto *type = Rev2Params::find ("fxtype"), *sync = Rev2Params::find ("fxsync"); type != nullptr && sync != nullptr)
            {
                const int t = panel.processor.getValue (*type, panel.layer);
                if (t >= 1 && t <= 3 && panel.processor.getValue (*sync, panel.layer) != 0)
                    return Rev2Params::find ("fxdiv");
            }
        return Rev2Params::find (panel.resolve (idTemplate));
    }

    void refresh()
    {
        auto* d = def();
        if (d == nullptr)
            return;

        const juce::ScopedValueSetter<bool> svs (updating, true);
        const auto v = panel.processor.getValue (*d, panel.layer);

        // The two effect knobs are named after what they do in the chosen effect.
        if (idTemplate == "fxp1" || idTemplate == "fxp2")
            if (auto* type = Rev2Params::find ("fxtype"))
            {
                static const char* const names[14][2] = {
                    { "Param 1", "Param 2" }, { "Time", "Feedback" }, { "Time", "Feedback" }, { "Time", "Feedback" },
                    { "Rate", "Depth" }, { "Rate", "Depth" }, { "Rate", "Depth" }, { "Rate", "Depth" },
                    { "Rate", "Depth" }, { "Rate", "Depth" }, { "Time", "Color" }, { "Tuning", "Track" },
                    { "Gain", "Tone" }, { "Cutoff", "Reso" } };
                label = names[juce::jlimit (0, 13, panel.processor.getValue (*type, panel.layer))][idTemplate == "fxp1" ? 0 : 1];
            }

        if (kind == Kind::knob)
        {
            slider.setRange (d->min, d->max, 1.0);
            slider.setDoubleClickReturnValue (true, d->display == Rev2Params::Display::Signed127 ? 127.0
                                                  : d->display == Rev2Params::Display::Centre50 ? 50.0 : d->min);
            slider.setValue (v, juce::dontSendNotification);
        }
        else if (kind == Kind::choice)
        {
            if (combo.getNumItems() != (d->choices != nullptr ? d->choices->size() : 0))
            {
                combo.clear (juce::dontSendNotification);
                if (d->choices != nullptr)
                    combo.addItemList (*d->choices, 1);
            }
            combo.setSelectedItemIndex (v, juce::dontSendNotification);
        }
        else
        {
            led.setToggleState (v != 0, juce::dontSendNotification);
        }
        valueText = textFor (*d, v);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        // Waiting for a controller knob: the name lights up.
        auto* d = def();
        const bool learning = d != nullptr && panel.processor.getMidiLearnTarget() == Rev2LinkProcessor::midiTargetFor (*d, panel.layer);
        if (learning && kind == Kind::led)
        {
            g.setColour (Rev2Colours::led);
            g.drawRoundedRectangle (r.toFloat().reduced (1.5f), 4.0f, 1.0f);
        }
        if (kind != Kind::led)
        {
            g.setColour (learning ? Rev2Colours::led : legend);
            g.setFont (Rev2Look::legendFont());
            g.drawFittedText (juce::String (label).toUpperCase(), r.removeFromBottom (24), juce::Justification::centredTop, 2);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        if (kind == Kind::knob)
        {
            r.removeFromBottom (24);
            const int d = juce::jmin (r.getWidth(), r.getHeight(), 52);
            slider.setBounds (r.withSizeKeepingCentre (d, d));
        }
        else if (kind == Kind::choice)
        {
            r.removeFromBottom (24);
            combo.setBounds (r.withSizeKeepingCentre (r.getWidth() - 6, 20));
        }
        else
        {
            led.setBounds (r.withTrimmedTop (juce::jmax (0, (r.getHeight() - 44) / 2)).withHeight (44));
        }
    }

private:
    enum class Kind { knob, led, choice };

    void changed (int v)
    {
        if (auto* d = def())
        {
            panel.processor.setValue (*d, panel.layer, v);
            valueText = textFor (*d, v);
            panel.showValue (label, valueText);
            repaint();
            if (idTemplate == "fxtype" || idTemplate == "fxsync" || idTemplate == "lfo{l}sync")
                panel.refreshAll();
        }
    }

    // With Clock Sync on, an LFO's rate is a length in sequencer steps (16ths), nine knob steps each.
    juce::String textFor (const Rev2Params::Def& d, int v) const
    {
        if (idTemplate == "lfo{l}rate")
            if (auto* sync = Rev2Params::find (panel.resolve ("lfo{l}sync")); sync != nullptr && panel.processor.getValue (*sync, panel.layer) != 0)
            {
                static const char* const names[] = { "32 steps", "16 steps", "8 steps", "6 steps", "4 steps", "3 steps", "2 steps", "1.5 steps", "1 step",
                                                     "2/3 step", "1/2 step", "1/3 step", "1/4 step", "1/6 step", "1/8 step", "1/16 step" };
                return names[juce::jlimit (0, 15, v / 9)];
            }
        return Rev2Params::format (d, v);
    }

    Rev2Panel& panel;
    juce::String idTemplate;
    juce::String label;
    Kind kind = Kind::knob;
    MapClick<juce::Slider> slider;
    MapClick<juce::ComboBox> combo;
    MapClick<juce::ToggleButton> led;
    juce::String valueText;
    bool updating = false;
};

//==============================================================================
// Envelope shape in a little display, redrawn as the knobs move.
class EnvGraph : public juce::Component
{
public:
    EnvGraph (Rev2Panel& p, juce::String idPrefix) : panel (p), prefix (std::move (idPrefix)) {}

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (2.0f, 6.0f);
        g.setColour (lcdBack.darker (0.4f));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (lcdText.withAlpha (0.08f));
        for (int i = 1; i < 4; ++i)
            g.drawHorizontalLine ((int) (r.getY() + r.getHeight() * (float) i / 4.0f), r.getX(), r.getRight());

        auto get = [this] (const char* name)
        {
            auto* d = Rev2Params::find (prefix + name);
            return d != nullptr ? (float) panel.processor.getValue (*d, panel.layer) / 127.0f : 0.0f;
        };
        const auto dl = get ("delay"), a = get ("attack"), dc = get ("decay"), s = get ("sustain"), rl = get ("release");

        const auto inner = r.reduced (6.0f, 6.0f);
        const auto unit = inner.getWidth() / 4.4f; // each stage up to one unit, plus a sustain plateau
        float x = inner.getX();
        const auto bottom = inner.getBottom(), top = inner.getY();
        const auto sy = bottom - s * inner.getHeight();

        juce::Path p;
        p.startNewSubPath (x, bottom);
        x += dl * unit * 0.6f;       p.lineTo (x, bottom);
        x += a * unit + 1.0f;        p.lineTo (x, top);
        x += dc * unit + 1.0f;       p.lineTo (x, sy);
        x += unit * 0.6f;            p.lineTo (x, sy);
        x += rl * unit + 1.0f;       p.lineTo (x, bottom);

        auto fill = p;
        fill.closeSubPath();
        g.setColour (lcdText.withAlpha (0.18f));
        g.fillPath (fill);
        g.setColour (lcdText);
        g.strokePath (p, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

private:
    Rev2Panel& panel;
    juce::String prefix;
};

//==============================================================================
// A dimmed layer over the panel holding one box. Click outside the box to close.
class Overlay : public juce::Component
{
public:
    Overlay (Rev2Panel& p, juce::String titleText, juce::Rectangle<int> boxBounds)
        : panel (p), title (std::move (titleText)), box (boxBounds)
    {
        setBounds (0, 0, Rev2Panel::panelWidth, Rev2Panel::panelHeight);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.6f));
        const auto r = box.toFloat();
        g.setColour (section);
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (legend.withAlpha (0.7f));
        g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
        g.setColour (legend);
        g.setFont (Rev2Look::legendFont (12.0f));
        g.drawText (title, box.withHeight (30), juce::Justification::centred);
        if (onPaint)
            onPaint (g, box);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! box.contains (e.getPosition()))
            panel.closeOverlays();
    }

    std::function<void (juce::Graphics&, juce::Rectangle<int>)> onPaint;

protected:
    Rev2Panel& panel;
    juce::String title;

public:
    juce::Rectangle<int> box;
};

//==============================================================================
// The preset library, over the whole panel (see PresetTags.h). It closes with its own
// buttons, Esc, Return or a double-click, never by clicking beside it.
class PresetBrowser : public Overlay,
                      private juce::Timer
{
public:
    explicit PresetBrowser (Rev2Panel& p)
        : Overlay (p, {}, juce::Rectangle<int> (Rev2Panel::panelWidth - 80, Rev2Panel::panelHeight - 50).withCentre ({ Rev2Panel::panelWidth / 2, Rev2Panel::panelHeight / 2 })),
          browser (p.processor, { lcdText, dimLegend, led.withAlpha (0.85f), frame, lcdBack }, [] (float size) { return Rev2Look::legendFont (size); })
    {
        browser.setBounds (box.reduced (16, 14));
        browser.onClose = [this] { panel.closeOverlays(); };
        browser.onError = [this] (const juce::String& message) { panel.showValue ("Save", message); };
        browser.beforeMenu = [this]
        {
            browser.menuItems[1].first = panel.processor.isCopyingFromSynth() ? "Stop copying from the Rev2" : "Copy every program from the Rev2";
        };
        browser.menuItems = {
            { "Choose the preset folder...", [this] { chooseFolder(); } },
            { "Copy every program from the Rev2", [this] { panel.processor.toggleCopyFromSynth(); } },
            { "Send my favourites to the Rev2...", [this] { askSendFavourites(); } },
            { "Put a backup back on the Rev2...", [this] { askRestore(); } },
            { "Show the Rev2 backups in Finder", [this] { auto f = panel.processor.getBackupFolder(); f.createDirectory(); f.revealToUser(); } },
        };
        browser.isHidden = [this] (int index) { return panel.processor.isHidden (index); };
        browser.onDeleteKey = [this] (int index) { askDelete (index); };
        browser.addRowItems = [this] (juce::PopupMenu& menu, int index)
        {
            auto& proc = panel.processor;
            menu.addItem (1000, "Store in a Rev2 slot...");
            if (proc.isHidden (index))
                menu.addItem (1002, "Show again (unhide)");
            else
                menu.addItem (1001, proc.hasOwnFile (index) ? "Delete (move to the Trash)..." : "Delete (hide from the list)...");
        };
        browser.rowItemChosen = [this] (int id, int index)
        {
            if (id == 1000)       askStore (index);
            else if (id == 1001)  askDelete (index);
            else if (id == 1002)  { panel.processor.unhidePreset (index); rebuild(); }
        };
        addAndMakeVisible (browser);
        if (panel.processor.isSlotJobRunning())
            showProgress();

        // Look again every time it opens, so banks added since (like From Diva) show up.
        panel.processor.rescanPresets();
        rebuild();
    }

    void mouseDown (const juce::MouseEvent&) override {}

    void askForScreenshot (int question)
    {
        if (question == 1)       askStore (3);
        else if (question == 2)  askSendFavourites();
        else if (question == 3)  askDelete (3);
    }

    void rebuild()
    {
        const auto folder = panel.processor.getPresetFolder();
        browser.setFolderText (folder.isDirectory() ? folder.getFullPathName() : "Choose a folder containing .syx preset files (MENU)");
        browser.rebuild();
    }

private:
    // Everything that deletes, or writes to the Rev2's own memory, asks in the bottom row first.
    void say (const juce::String& text) { browser.showBar (text, {}, nullptr, {}, {}, "OK"); }

    // The preset a question was asked about, as long as the list hasn't changed under it.
    bool stillThere (int index, const juce::String& key) const
    {
        auto& presets = panel.processor.getPresets();
        return juce::isPositiveAndBelow (index, (int) presets.size()) && presets[(size_t) index].tagKey() == key;
    }

    void askDelete (int index)
    {
        auto& proc = panel.processor;
        if (busy() || ! juce::isPositiveAndBelow (index, (int) proc.getPresets().size()) || proc.isHidden (index))
            return;
        const auto& p = proc.getPresets()[(size_t) index];
        const bool trash = proc.hasOwnFile (index);
        browser.showBar (trash ? "Delete \"" + p.name + "\"? Its file goes to the Trash."
                               : "Hide \"" + p.name + "\"? It stays in its bank file. MENU > Show hidden presets brings it back.",
                         trash ? "DELETE" : "HIDE",
                         [this, index, key = p.tagKey()] (int, int)
                         {
                             if (! stillThere (index, key))
                                 return;
                             const auto result = panel.processor.deletePreset (index);
                             rebuild();
                             if (result.failed())
                                 say (result.getErrorMessage());
                         });
    }

    void askStore (int index)
    {
        auto& proc = panel.processor;
        if (busy() || ! juce::isPositiveAndBelow (index, (int) proc.getPresets().size()))
            return;
        const auto& p = proc.getPresets()[(size_t) index];
        juce::StringArray slots;
        for (int i = 1; i <= 128; ++i)
            slots.add ("P" + juce::String (i).paddedLeft ('0', 3));
        browser.showBar ("Store \"" + p.name + "\" on the Rev2, replacing what is in this slot (backed up first):", "STORE",
                         [this, index, key = p.tagKey()] (int bank, int slot)
                         {
                             if (! stillThere (index, key))
                                 return;
                             const auto result = panel.processor.storePresetToSlot (index, bank, slot);
                             if (result.failed()) say (result.getErrorMessage()); else showProgress();
                         },
                         { "U1", "U2", "U3", "U4" }, slots);
        browser.setBarChoice (3, 127);   // the last slot of the last bank, the one least likely to be missed
    }

    void askSendFavourites()
    {
        auto& proc = panel.processor;
        if (busy())
            return;
        juce::String problem;
        const auto plan = proc.favouritesPlan (problem);
        if (plan.empty())
        {
            say (problem);
            return;
        }
        int favourites = 0;
        for (int i = 0; i < (int) proc.getPresets().size(); ++i)
            if (proc.isFavourite (i) && ! proc.isHidden (i))
                ++favourites;
        browser.showBar ("Fill the Rev2's U1 to U4 with your " + juce::String (favourites) + " favourites and blank the other "
                             + juce::String (512 - favourites) + " slots? All 512 are backed up first.", "SEND",
                         [this] (int, int)
                         {
                             const auto result = panel.processor.sendFavouritesToSynth();
                             if (result.failed()) say (result.getErrorMessage()); else showProgress();
                         });
    }

    void askRestore()
    {
        if (busy())
            return;
        const auto names = panel.processor.slotBackups();
        if (names.isEmpty())
        {
            say ("No backups yet. One is made every time something is stored on the Rev2.");
            return;
        }
        browser.showBar ("Put this backup back on the Rev2 (what is there now is backed up first):", "RESTORE",
                         [this, names] (int choice, int)
                         {
                             const auto result = panel.processor.restoreBackup (names[choice]);
                             if (result.failed()) say (result.getErrorMessage()); else showProgress();
                         },
                         names);
    }

    // While something is being written to the Rev2 the bottom row belongs to its progress.
    bool busy()
    {
        if (! panel.processor.isSlotJobRunning())
            return false;
        showProgress();
        return true;
    }

    void showProgress()
    {
        browser.showBar (panel.processor.slotJobText(), {}, nullptr, {}, {}, "STOP", [this] { panel.processor.stopSlotJob(); });
        startTimerHz (5);
    }

    void timerCallback() override
    {
        auto& proc = panel.processor;
        if (proc.isSlotJobRunning())
        {
            if (browser.isBarShowing())
                browser.setBarText (proc.slotJobText());
            else
                showProgress();
            return;
        }
        stopTimer();
        say (proc.slotJobText());
    }

    void chooseFolder()
    {
        auto start = panel.processor.getPresetFolder();
        if (! start.isDirectory())
            start = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        chooser = std::make_unique<juce::FileChooser> ("Choose your Rev2 preset folder", start);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = juce::Component::SafePointer<PresetBrowser> (this)] (const juce::FileChooser& fc)
                              {
                                  if (safe != nullptr && fc.getResult().isDirectory())
                                      safe->panel.processor.setPresetFolder (fc.getResult());
                              });
    }

    PresetTags::Browser<Rev2LinkProcessor> browser;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
// One track of the gated sequencer: 16 steps drawn as bars.
class StepRow : public juce::Component
{
public:
    StepRow (Rev2Panel& p, int trackIndex) : panel (p), track (trackIndex) {}

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const float w = area.getWidth() / 16.0f;
        for (int s = 0; s < 16; ++s)
        {
            const auto cell = juce::Rectangle<float> (area.getX() + w * (float) s, area.getY(), w, area.getHeight()).reduced (2.0f, 0.0f);
            g.setColour (lcdBack);
            g.fillRoundedRectangle (cell, 2.0f);
            const int v = value (s);
            if (v <= 125)
            {
                g.setColour (s % 4 == 0 ? legend : legend.withAlpha (0.7f));
                const float h = juce::jmax (2.0f, cell.getHeight() * (float) v / 125.0f);
                g.fillRoundedRectangle (cell.withTop (cell.getBottom() - h), 2.0f);
            }
            else
            {
                g.setColour (v == 126 ? led : dimLegend.brighter (0.4f));
                g.setFont (Rev2Look::legendFont (9.0f));
                g.drawFittedText (v == 126 ? "RESET" : "REST", cell.toNearestInt(), juce::Justification::centred, 1);
            }
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int s = stepAt (e);
        if (e.mods.isPopupMenu() || e.mods.isAltDown())
        {
            // Cycle: a value, then rest (track 1 only), then reset, then back to a value.
            const int v = value (s);
            set (s, v <= 125 ? (track == 0 ? 127 : 126) : v == 127 ? 126 : 0);
            specialClick = true;
            return;
        }
        specialClick = false;
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (specialClick)
            return;
        const float y = juce::jlimit (0.0f, 1.0f, 1.0f - (float) e.y / (float) juce::jmax (1, getHeight()));
        set (stepAt (e), juce::roundToInt (y * 125.0f));
    }

private:
    const Rev2Params::Def* def (int s) const { return Rev2Params::find ("seq" + juce::String (track + 1) + "step" + juce::String (s + 1)); }
    int stepAt (const juce::MouseEvent& e) const { return juce::jlimit (0, 15, e.x * 16 / juce::jmax (1, getWidth())); }
    int value (int s) const { auto* d = def (s); return d != nullptr ? panel.processor.getValue (*d, panel.layer) : 0; }

    void set (int s, int v)
    {
        auto* d = def (s);
        if (d == nullptr || v == value (s))
            return;
        panel.processor.setValue (*d, panel.layer, v);
        panel.showValue ("Track " + juce::String (track + 1) + " step " + juce::String (s + 1),
                         v == 126 ? juce::String ("Reset") : v == 127 ? juce::String ("Rest") : juce::String (v));
        repaint();
    }

    Rev2Panel& panel;
    const int track;
    bool specialClick = false;
};

// The gated sequencer's four tracks.
class SeqEditor : public Overlay
{
public:
    explicit SeqEditor (Rev2Panel& p)
        : Overlay (p, "SEQUENCER", juce::Rectangle<int> (820, 560).withCentre ({ Rev2Panel::panelWidth / 2, Rev2Panel::panelHeight / 2 }))
    {
        auto inner = box.reduced (20).withTrimmedTop (26).withTrimmedBottom (34);
        auto top = inner.removeFromTop (78);
        for (auto* id : { "seqtype", "seqmode" })
        {
            auto* c = dests.add (new PanelControl (p, id));
            c->setBounds (top.removeFromLeft (170));
            top.removeFromLeft (10);
            addAndMakeVisible (c);
        }
        const int rowH = inner.getHeight() / 4;
        for (int t = 0; t < 4; ++t)
        {
            auto row = inner.removeFromTop (rowH).reduced (0, 6);
            auto* dest = dests.add (new PanelControl (p, "seq" + juce::String (t + 1) + "dest"));
            dest->setBounds (row.removeFromLeft (170));
            row.removeFromLeft (10);
            auto* steps = rows.add (new StepRow (p, t));
            steps->setBounds (row);
            addAndMakeVisible (dest);
            addAndMakeVisible (steps);
        }
        onPaint = [] (juce::Graphics& g, juce::Rectangle<int> area)
        {
            g.setColour (dimLegend.brighter (0.3f));
            g.setFont (Rev2Look::legendFont (11.0f));
            g.drawFittedText ("The four tracks below are the gated sequencer. Drag a step to set it, right-click it for Rest (track 1) or Reset. "
                              "Sequences play when SEQ is on.",
                              area.reduced (20, 0).removeFromBottom (40), juce::Justification::centred, 2);
        };
    }

    void refresh()
    {
        for (auto* d : dests)
            d->refresh();
        repaint();
    }

private:
    juce::OwnedArray<PanelControl> dests;
    juce::OwnedArray<StepRow> rows;
};

//==============================================================================
// Alternate versions of the patch that was loaded when this was opened.
class VariationsBox : public Overlay
{
public:
    explicit VariationsBox (Rev2Panel& p)
        : Overlay (p, "VARIATIONS", juce::Rectangle<int> (460, 330).withCentre ({ Rev2Panel::panelWidth / 2, Rev2Panel::panelHeight / 2 })),
          base (p.processor.getProgram()), baseName (p.processor.getPatchName())
    {
        auto inner = box.reduced (20).withTrimmedTop (44);
        const auto& names = Rev2Variations::names();
        const int rowH = 40, colW = inner.getWidth() / 2;
        for (int i = 0; i < names.size(); ++i)
        {
            auto* b = buttons.add (new juce::TextButton (names[i]));
            b->setBounds (juce::Rectangle<int> (inner.getX() + (i % 2) * colW, inner.getY() + (i / 2) * rowH, colW, rowH).reduced (4, 5));
            b->onClick = [this, i] { choose (i); };
            addAndMakeVisible (b);
        }

        auto bottom = inner.removeFromBottom (36);
        original.setBounds (bottom.removeFromLeft (colW).reduced (4, 4));
        keep.setBounds (bottom.reduced (4, 4));
        original.onClick = [this] { choose (-1); };
        keep.onClick = [this]
        {
            const auto result = panel.processor.saveCurrentToFolder();
            if (result.failed())
                panel.showValue ("Keep", result.getErrorMessage());
        };
        addAndMakeVisible (original);
        addAndMakeVisible (keep);

        onPaint = [this] (juce::Graphics& g, juce::Rectangle<int> area)
        {
            g.setColour (dimLegend.brighter (0.3f));
            g.setFont (Rev2Look::legendFont (11.0f));
            g.drawText ("OF  " + baseName.toUpperCase(), area.withTrimmedTop (28).withHeight (16), juce::Justification::centred);
        };
        choose (-1, false);
    }

private:
    void choose (int kind, bool apply = true)
    {
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setToggleState (i == kind, juce::dontSendNotification);
        original.setToggleState (kind < 0, juce::dontSendNotification);
        if (! apply)
            return;
        if (kind < 0)
            panel.processor.setProgram (base, "Back to the original: " + baseName);
        else
            panel.processor.setProgram (Rev2Variations::make (base, kind, random),
                                        "Variation: " + Rev2Variations::names()[kind].toLowerCase());
    }

    juce::MemoryBlock base;
    juce::String baseName;
    juce::Random random;
    juce::OwnedArray<juce::TextButton> buttons;
    juce::TextButton original { "ORIGINAL" }, keep { "KEEP THIS ONE" };
};

//==============================================================================
// The last printed take. Drag it out of the plugin onto a track.
class TakeChip : public juce::Component
{
public:
    explicit TakeChip (Rev2Panel& p) : panel (p) {}

    void paint (juce::Graphics& g) override
    {
        const bool has = panel.processor.getLastPrint().existsAsFile();
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (has ? juce::Colour (0xff2c2c2c) : juce::Colour (0xff1e1e1e));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (has ? legend.withAlpha (0.7f) : frame);
        const float dashes[] = { 4.0f, 3.0f };
        juce::Path outline, dashed;
        outline.addRoundedRectangle (r, 3.0f);
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
        g.fillPath (dashed);
        g.setColour (has ? legend : dimLegend.darker (0.3f));
        g.setFont (Rev2Look::legendFont (10.5f));
        g.drawText (has ? "DRAG TAKE" : "NO TAKE", getLocalBounds(), juce::Justification::centred);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto file = panel.processor.getLastPrint();
        if (dragging || ! file.existsAsFile() || e.getDistanceFromDragStart() < 4)
            return;
        dragging = true;
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this,
                                                                    [safe = juce::Component::SafePointer<TakeChip> (this)]
                                                                    {
                                                                        if (safe != nullptr)
                                                                            safe->dragging = false;
                                                                    });
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        dragging = false;
        const auto file = panel.processor.getLastPrint();
        if (file.existsAsFile() && ! e.mouseWasDraggedSinceMouseDown())
            file.revealToUser();
    }

private:
    Rev2Panel& panel;
    bool dragging = false;
};

//==============================================================================
namespace
{
    struct SectionSpec { const char* title; std::vector<juce::String> items; };

    // Each item is a parameter id, or a #special. "*2" makes it two cells wide.
    const std::vector<std::vector<SectionSpec>> layoutRows {
        { { "",               { "#display*6" } },
          { "PATCH",          { "#presets*2", "#vary*2", "#grab*2", "#send*2" } },
          { "PRINT",          { "#print*2", "#take*2" } },
          { "LAYER",          { "#layerA", "#layerB", "layermode*2", "splitpoint" } },
          { "CLOCK",          { "bpm", "clockdiv*2" } },
          { "OUTPUT",         { "#volume", "#noise" } },
          { " ",              { "#setup*2" } } },

        { { "OSCILLATOR 1",   { "osc1freq", "osc1fine", "osc1shape", "osc1shapemod", "osc1glide", "osc1key", "osc1reset" } },
          { "OSCILLATOR 2",   { "osc2freq", "osc2fine", "osc2shape", "osc2shapemod", "osc2glide", "osc2key", "osc2reset" } },
          { "MIXER",          { "mix", "sub", "noise", "slop", "sync" } } },

        { { "LOW-PASS FILTER",{ "cutoff", "reso", "keyamt", "audiomod", "poles", "fenvamt", "fenvvel" } },
          { "FILTER ENVELOPE",{ "fenvdelay", "fenvattack", "fenvdecay", "fenvsustain", "fenvrelease", "#graph:fenv*2" } },
          { "UNISON",         { "unison", "unisondetune", "unisonmode*2", "keymode*2" } } },

        { { "AMPLIFIER",      { "vcalevel", "aenvamt", "aenvvel", "volume", "spread", "panmode*2" } },
          { "AMP ENVELOPE",   { "aenvdelay", "aenvattack", "aenvdecay", "aenvsustain", "aenvrelease", "#graph:aenv*2" } },
          { "EFFECT",         { "fxon", "fxtype*2", "fxmix", "fxp1", "fxp2", "fxsync" } } },

        { { "LFO",            { "#lfosel", "lfo{l}rate", "lfo{l}shape*2", "lfo{l}amt", "lfo{l}dest*2", "lfo{l}sync", "lfo{l}keysync" } },
          { "GLIDE",          { "glide", "glidemode*2", "bendrange" } },
          { "ENVELOPE 3",     { "env3dest*2", "env3amt", "env3vel", "env3delay", "env3attack", "env3decay", "env3sustain", "env3release", "env3repeat", "#graph:env3*2" } } },

        { { "MODULATION",     { "#modsel*2", "mod{m}src*2", "mod{m}amt", "mod{m}dest*2" } },
          { "MOD WHEEL",      { "wheelamt", "wheeldest*2" } },
          { "PRESSURE",       { "pressamt", "pressdest*2" } },
          { "VELOCITY",       { "velamt", "veldest*2" } },
          { "ARP / SEQUENCER",{ "arp", "arpmode*2", "arprange", "arprepeats", "arprelatch", "#seq", "#steps*2" } } },
    };

    constexpr int cheek = 24, margin = 8, gap = 7, topRowHeight = 92, rowHeight = 106, titleHeight = 18;

    int cellsOf (const juce::String& item)
    {
        const auto n = item.fromLastOccurrenceOf ("*", false, false);
        return item.contains ("*") ? n.getIntValue() : 1;
    }
}

Rev2Panel::Rev2Panel (Rev2LinkProcessor& p) : processor (p)
{
    setLookAndFeel (&look);
    setSize (panelWidth, panelHeight);
    buildLayout();

    // Setup box: connection and instrument settings, tucked away so the panel stays clear.
    setupBox = juce::Rectangle<int> (560, 420).withCentre ({ panelWidth / 2, panelHeight / 2 });
    {
        auto* o = new Overlay (*this, "SETUP", setupBox);
        o->onPaint = [this] (juce::Graphics& g, juce::Rectangle<int> box) { paintSetup (g, box); };
        setupOverlay.reset (o);
        addChildComponent (o);

        auto inner = setupBox.reduced (20).withTrimmedTop (22);
        auto row1 = inner.removeFromTop (60);
        outPort.setBounds (row1.removeFromLeft (200).withTrimmedTop (18).withHeight (22));
        row1.removeFromLeft (12);
        inPort.setBounds (row1.removeFromLeft (200).withTrimmedTop (18).withHeight (22));
        row1.removeFromLeft (12);
        channelBox.setBounds (row1.withTrimmedTop (18).withHeight (22));

        auto rowAudio = inner.removeFromTop (60);
        audioBox.setBounds (rowAudio.removeFromLeft (412).withTrimmedTop (18).withHeight (22));
        rowAudio.removeFromLeft (12);
        soundBox.setBounds (rowAudio.withTrimmedTop (18).withHeight (22));

        inner.removeFromTop (10);
        auto row2 = inner.removeFromTop (92);
        const int w = row2.getWidth() / 6;
        playLed.setBounds (row2.removeFromLeft (w).withSizeKeepingCentre (w, 44));
        followLed.setBounds (row2.removeFromLeft (w).withSizeKeepingCentre (w, 44));
        sendOnLoadLed.setBounds (row2.removeFromLeft (w).withSizeKeepingCentre (w, 44));
        latencyKnob.setBounds (row2.removeFromLeft (w).withSizeKeepingCentre (48, 48));
        measureButton.setBounds (row2.removeFromLeft (w).withSizeKeepingCentre (w - 8, 24));
        meterArea = row2.withSizeKeepingCentre (10, 46);
        fromRev2Area = inner.removeFromTop (30);
        // BANK TEST is off the panel since v0.6.26 (Tim, 22 Dec: the full play-through is
        // recorded). The run and its button's wiring stay, so a later engine can be checked
        // against the same patches: add bankButton back here and to the list below.
        extraButton.setBounds (inner.removeFromBottom (30).removeFromLeft (150).reduced (0, 2));
        inner.removeFromBottom (4);
        calibrateButton.setBounds (inner.removeFromBottom (30).removeFromLeft (150).reduced (0, 2));
        inner.removeFromBottom (4);
        matchButton.setBounds (inner.removeFromBottom (30).removeFromLeft (150).reduced (0, 2));

        for (juce::Component* c : std::initializer_list<juce::Component*> { &outPort, &inPort, &channelBox, &audioBox, &soundBox, &playLed, &followLed,
                                                                            &sendOnLoadLed, &latencyKnob, &measureButton, &calibrateButton, &extraButton, &matchButton })
            o->addAndMakeVisible (c);
    }

    outPort.onChange = [this]
    {
        const auto i = outPort.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (i, outIds.size()))
            processor.setPorts (outIds[i], processor.getLink().getInputId());
    };
    inPort.onChange = [this]
    {
        const auto i = inPort.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (i, inIds.size()))
            processor.setPorts (processor.getLink().getOutputId(), inIds[i]);
    };
    audioBox.onChange = [this]
    {
        const auto i = audioBox.getSelectedItemIndex() - 1;
        if (i < 0)
            processor.setAudioInput ({}, 0);
        else if (i < (int) audioChoices.size())
            processor.setAudioInput (audioChoices[(size_t) i].device, audioChoices[(size_t) i].firstChannel);
    };
    soundBox.addItemList ({ "AUTO", "REV2", "SOFT SYNTH" }, 1);
    soundBox.onChange = [this] { processor.soundMode = soundBox.getSelectedItemIndex(); };
    for (int i = 1; i <= 16; ++i)
        channelBox.addItem ("CH " + juce::String (i), i);
    channelBox.onChange = [this] { processor.midiChannel = channelBox.getSelectedId(); };

    grabButton.onClick = [this] { processor.grab(); };
    sendButton.onClick = [this] { processor.sendPatch (true); };
    prevButton.onClick = [this] { processor.stepPreset (-1); };
    nextButton.onClick = [this] { processor.stepPreset (1); };
    measureButton.onClick = [this] { processor.startLatencyMeasure(); };
    printButton.onClick = [this] { processor.togglePrint(); };
    calibrateButton.onClick = [this] { processor.toggleCalibration();             setupOverlay->repaint(); };
    extraButton.onClick     = [this] { processor.toggleCalibration (true);        setupOverlay->repaint(); };
    bankButton.onClick      = [this] { processor.toggleCalibration (false, true); setupOverlay->repaint(); };
    matchButton.onClick = [this] { processor.startMatch(); };
    varyButton.onClick = [this]
    {
        if (! processor.hasPatch())
        {
            showValue ("Vary", "No patch yet. Press GRAB first.");
            return;
        }
        varyOverlay = std::make_unique<VariationsBox> (*this);
        addAndMakeVisible (*varyOverlay);
        stopButtonsTakingKeys (*varyOverlay);
    };
    stepsButton.onClick = [this]
    {
        seqOverlay = std::make_unique<SeqEditor> (*this);
        addAndMakeVisible (*seqOverlay);
        stopButtonsTakingKeys (*seqOverlay);
    };
    addAndMakeVisible (stepsButton);
    followLed.onClick = [this] { processor.setFollowHardware (followLed.getToggleState()); };
    playLed.onClick = [this] { processor.playFromLogic = playLed.getToggleState(); };
    sendOnLoadLed.onClick = [this] { processor.sendOnLoad = sendOnLoadLed.getToggleState(); };
    seqLed.onClick = [this] { processor.setSeqPlay (seqLed.getToggleState()); };
    addAndMakeVisible (seqLed);

    setupButton.onClick = [this]
    {
        refreshPorts();
        refreshAudioChoices();
        processor.ensurePresets();   // so BANK TEST's patch count is right before PRESETS has been opened
        setupOverlay->setVisible (true);
        setupOverlay->toFront (false);
    };
    presetsButton.onClick = [this]
    {
        presetOverlay = std::make_unique<PresetBrowser> (*this);
        addAndMakeVisible (*presetOverlay);
        stopButtonsTakingKeys (*presetOverlay);
    };

    layerA.onClick = [this] { selectLayer (0); };
    layerB.onClick = [this] { selectLayer (1); };

    latencyKnob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    latencyKnob.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    latencyKnob.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    latencyKnob.setRange (0.0, 100.0, 0.1);
    latencyKnob.onValueChange = [this] { processor.setLatencyMs (latencyKnob.getValue()); };

    volumeKnob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    volumeKnob.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    volumeKnob.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    volumeKnob.setNormalisableRange ({ -60.0, 12.0, 0.1, 2.0 });
    volumeKnob.setDoubleClickReturnValue (true, 0.0);
    volumeKnob.onDragStart = [this] { processor.getVolume().beginChangeGesture(); };
    volumeKnob.onDragEnd = [this] { processor.getVolume().endChangeGesture(); };
    volumeKnob.onValueChange = [this]
    {
        processor.getVolume().setValueNotifyingHost (processor.getVolume().convertTo0to1 ((float) volumeKnob.getValue()));
        repaint (volumeLabel);
    };
    addAndMakeVisible (volumeKnob);
    volumeKnob.onContext = [this] { showMapMenu (Rev2LinkProcessor::midiTargetVolume, volumeKnob); };
    noiseKnob.onContext = [this] { showMapMenu (Rev2LinkProcessor::midiTargetNoise, noiseKnob); };

    // Soft synth noise floor: 0 dB is the Rev2's own, the bottom of the knob is none.
    noiseKnob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    noiseKnob.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    noiseKnob.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    noiseKnob.setRange (-40.0, 40.0, 0.5);
    noiseKnob.setDoubleClickReturnValue (true, 0.0);
    noiseKnob.setValue (processor.getNoise().get(), juce::dontSendNotification);
    noiseKnob.onDragStart = [this] { processor.getNoise().beginChangeGesture(); };
    noiseKnob.onDragEnd = [this] { processor.getNoise().endChangeGesture(); };
    noiseKnob.onValueChange = [this]
    {
        processor.getNoise().setValueNotifyingHost (processor.getNoise().convertTo0to1 ((float) noiseKnob.getValue()));
        repaint (noiseLabel);
    };
    addAndMakeVisible (noiseKnob);

    for (juce::Component* c : std::initializer_list<juce::Component*> { &grabButton, &sendButton, &presetsButton, &setupButton, &printButton, &varyButton,
                                                                        &prevButton, &nextButton, &layerA, &layerB })
        addAndMakeVisible (c);

    refreshPorts();
    refreshOptions();
    refreshPrint();
    selectLayer (0);
    selectLfo (0);
    selectMod (0);

    processor.addChangeListener (this);
    processor.setEditorOpen (true);
    startTimerHz (30);

    if ((! processor.hasPatch() || processor.isStandInPatch()) && processor.getLink().isOutputOpen())
        processor.grab();
}

Rev2Panel::~Rev2Panel()
{
    juce::PopupMenu::dismissAllActiveMenus();
    processor.cancelMidiLearn();
    processor.setEditorOpen (false);
    processor.removeChangeListener (this);
    presetOverlay.reset();
    varyOverlay.reset();
    seqOverlay.reset();
    setupOverlay.reset();
    setLookAndFeel (nullptr);
}

void Rev2Panel::closeOverlays()
{
    setupOverlay->setVisible (false);
    presetOverlay.reset();
    varyOverlay.reset();
    seqOverlay.reset();
}

juce::String Rev2Panel::resolve (const juce::String& t) const
{
    return t.replace ("{l}", juce::String (lfoSlot + 1)).replace ("{m}", juce::String (modSlot + 1));
}

void Rev2Panel::buildLayout()
{
    int y = margin;
    const int x0 = cheek + margin, width = panelWidth - 2 * (cheek + margin);

    for (size_t row = 0; row < layoutRows.size(); ++row)
    {
        const int h = row == 0 ? topRowHeight : rowHeight;
        const auto& specs = layoutRows[row];

        int totalCells = 0;
        for (auto& s : specs)
            for (auto& item : s.items)
                totalCells += cellsOf (item);

        const int pad = 8;
        const float cellW = (float) (width - gap * ((int) specs.size() - 1) - 2 * pad * (int) specs.size()) / (float) totalCells;

        float x = (float) x0;
        for (auto& s : specs)
        {
            int cells = 0;
            for (auto& item : s.items)
                cells += cellsOf (item);

            const auto secW = cellW * (float) cells + 2.0f * pad;
            const auto secBounds = juce::Rectangle<float> (x, (float) y, secW, (float) h).toNearestInt();
            sections.add ({ juce::String (s.title).trim(), secBounds });

            auto content = secBounds.reduced (pad, 0).withTrimmedTop (titleHeight + 2).withTrimmedBottom (4);
            float cx = (float) content.getX();
            for (auto& rawItem : s.items)
            {
                const auto n = cellsOf (rawItem);
                const auto item = rawItem.upToFirstOccurrenceOf ("*", false, false);
                const auto cell = juce::Rectangle<float> (cx, (float) content.getY(), cellW * (float) n, (float) content.getHeight()).toNearestInt();
                cx += cellW * (float) n;

                if (! item.startsWith ("#"))
                {
                    auto* c = controls.add (new PanelControl (*this, item));
                    c->setBounds (cell);
                    addAndMakeVisible (c);
                    continue;
                }

                const auto button = cell.withSizeKeepingCentre (cell.getWidth() - 8, 28);

                if (item == "#display")
                {
                    displayArea = secBounds;
                    auto arrows = displayArea.reduced (10).removeFromRight (30);
                    prevButton.setBounds (arrows.removeFromTop (arrows.getHeight() / 2).reduced (0, 3));
                    nextButton.setBounds (arrows.reduced (0, 3));
                }
                else if (item.startsWith ("#graph:"))
                {
                    auto* gph = graphs.add (new EnvGraph (*this, item.fromFirstOccurrenceOf (":", false, false)));
                    gph->setBounds (cell.reduced (4, 0));
                    addAndMakeVisible (gph);
                }
                else if (item == "#volume")
                {
                    volumeKnob.setBounds (cell.withTrimmedBottom (24).withSizeKeepingCentre (38, 38));
                    volumeLabel = cell.withTop (cell.getBottom() - 24);
                }
                else if (item == "#noise")
                {
                    noiseKnob.setBounds (cell.withTrimmedBottom (24).withSizeKeepingCentre (38, 38));
                    noiseLabel = cell.withTop (cell.getBottom() - 24);
                }
                else if (item == "#presets") presetsButton.setBounds (button);
                else if (item == "#grab")    grabButton.setBounds (button);
                else if (item == "#send")    sendButton.setBounds (button);
                else if (item == "#print")   printButton.setBounds (button);
                else if (item == "#vary")    varyButton.setBounds (button);
                else if (item == "#take")
                {
                    takeChip = std::make_unique<TakeChip> (*this);
                    takeChip->setBounds (button);
                    addAndMakeVisible (*takeChip);
        stopButtonsTakingKeys (*takeChip);
                }
                else if (item == "#setup")   setupButton.setBounds (secBounds.withSizeKeepingCentre (secBounds.getWidth() - 16, 28));
                else if (item == "#steps")   stepsButton.setBounds (button);
                else if (item == "#seq")     seqLed.setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 44));
                else if (item == "#layerA")  layerA.setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 44));
                else if (item == "#layerB")  layerB.setBounds (cell.withSizeKeepingCentre (cell.getWidth(), 44));
                else if (item == "#lfosel" || item == "#modsel")
                {
                    const bool lfo = item == "#lfosel";
                    const int count = lfo ? 4 : 8, perRow = lfo ? 2 : 4;
                    auto& list = lfo ? lfoButtons : modButtons;
                    const int rows = count / perRow;
                    const int bw = cell.getWidth() / perRow, bh = cell.getHeight() / rows;
                    for (int i = 0; i < count; ++i)
                    {
                        auto* b = list.add (new juce::ToggleButton (juce::String (i + 1)));
                        b->setBounds (cell.getX() + (i % perRow) * bw, cell.getY() + (i / perRow) * bh, bw, bh);
                        b->onClick = [this, lfo, i] { lfo ? selectLfo (i) : selectMod (i); };
                        addAndMakeVisible (b);
                    }
                }
            }
            x += secW + (float) gap;
        }
        y += h + gap;
    }
}

void Rev2Panel::refreshPorts()
{
    auto fill = [] (juce::ComboBox& box, juce::StringArray& ids, const juce::Array<juce::MidiDeviceInfo>& devices, const juce::String& current)
    {
        box.clear (juce::dontSendNotification);
        ids.clear();
        for (auto& d : devices)
        {
            ids.add (d.identifier);
            box.addItem (d.name, ids.size());
        }
        const auto idx = ids.indexOf (current);
        if (idx >= 0)
            box.setSelectedItemIndex (idx, juce::dontSendNotification);
        else
            box.setText ("NOT FOUND", juce::dontSendNotification);
    };
    fill (outPort, outIds, juce::MidiOutput::getAvailableDevices(), processor.getLink().getOutputId());
    fill (inPort, inIds, juce::MidiInput::getAvailableDevices(), processor.getLink().getInputId());
}

void Rev2Panel::refreshAudioChoices()
{
    audioChoices = processor.getAudioIn().scan();
    audioBox.clear (juce::dontSendNotification);
    audioBox.addItem ("LOGIC SIDE CHAIN", 1);
    int selected = 1;
    for (int i = 0; i < (int) audioChoices.size(); ++i)
    {
        const auto& c = audioChoices[(size_t) i];
        audioBox.addItem (c.label, i + 2);
        if (c.device == processor.getAudioDevice() && c.firstChannel == processor.getAudioChannel())
            selected = i + 2;
    }
    audioBox.setSelectedId (selected, juce::dontSendNotification);
    if (selected == 1 && processor.getAudioDevice().isNotEmpty())
        audioBox.setText (processor.getAudioDevice() + " (NOT FOUND)", juce::dontSendNotification);
}

void Rev2Panel::refreshPrint()
{
    using State = Rev2LinkProcessor::PrintState;
    const auto state = processor.getPrintState();
    printButton.setButtonText (state == State::armed ? "ARMED" : state == State::recording ? "STOP" : "PRINT");
    printButton.setToggleState (state == State::armed || state == State::recording, juce::dontSendNotification);
    if (takeChip != nullptr)
        takeChip->repaint();
}

void Rev2Panel::refreshOptions()
{
    channelBox.setSelectedId (processor.midiChannel, juce::dontSendNotification);
    const bool extraRun = processor.isExtraCalibration(), bankRun = processor.isBankCalibration();
    const bool fullRun = processor.isCalibrating() && ! extraRun && ! bankRun;
    bankButton.setButtonText (bankRun ? "STOP BANK TEST" : "BANK TEST");
    bankButton.setToggleState (bankRun, juce::dontSendNotification);
    bankButton.setEnabled (! fullRun && ! extraRun);
    calibrateButton.setButtonText (fullRun ? "STOP CALIBRATING" : "CALIBRATE");
    calibrateButton.setToggleState (fullRun, juce::dontSendNotification);
    calibrateButton.setEnabled (! extraRun && ! bankRun);
    extraButton.setButtonText (extraRun ? "STOP TESTS" : "EXTRA TESTS");
    extraButton.setToggleState (extraRun, juce::dontSendNotification);
    extraButton.setEnabled (! fullRun && ! bankRun);
    soundBox.setSelectedItemIndex (processor.soundMode, juce::dontSendNotification);
    followLed.setToggleState (processor.getFollowHardware(), juce::dontSendNotification);
    playLed.setToggleState (processor.playFromLogic, juce::dontSendNotification);
    sendOnLoadLed.setToggleState (processor.sendOnLoad, juce::dontSendNotification);
    seqLed.setToggleState (processor.seqPlay, juce::dontSendNotification);
    latencyKnob.setValue (processor.getLatencyMs(), juce::dontSendNotification);
    if (! volumeKnob.isMouseButtonDown() && std::abs ((float) volumeKnob.getValue() - processor.getVolume().get()) > 0.04f)
    {
        volumeKnob.setValue (processor.getVolume().get(), juce::dontSendNotification);   // Logic's automation moves it
        repaint (volumeLabel);
    }
}

void Rev2Panel::selectLayer (int l)
{
    layer = l;
    layerA.setToggleState (l == 0, juce::dontSendNotification);
    layerB.setToggleState (l == 1, juce::dontSendNotification);
    refreshAll();
}

void Rev2Panel::selectLfo (int i)
{
    lfoSlot = i;
    for (int k = 0; k < lfoButtons.size(); ++k)
        lfoButtons[k]->setToggleState (k == i, juce::dontSendNotification);
    refreshAll();
}

void Rev2Panel::selectMod (int i)
{
    modSlot = i;
    for (int k = 0; k < modButtons.size(); ++k)
        modButtons[k]->setToggleState (k == i, juce::dontSendNotification);
    refreshAll();
}

void Rev2Panel::refreshAll()
{
    for (auto* c : controls)
        c->refresh();
    if (auto* seq = dynamic_cast<SeqEditor*> (seqOverlay.get()))
        seq->refresh();
    for (auto* gph : graphs)
        gph->repaint();
    repaint (displayArea);
}

void Rev2Panel::showValue (const juce::String& label, const juce::String& value)
{
    touchedLabel = label;
    touchedValue = value;
    touchedAt = juce::Time::getMillisecondCounter();
    for (auto* gph : graphs)
        gph->repaint();
    repaint (displayArea);
}

void Rev2Panel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (setupOverlay->isVisible())
        setupOverlay->repaint();
    else
        refreshPorts();
    refreshOptions();
    refreshPrint();
    refreshAll();
    if (auto* browser = dynamic_cast<PresetBrowser*> (presetOverlay.get()))
        browser->rebuild();
}

void Rev2Panel::showMapMenu (int target, juce::Component& control)
{
    if (target < 0)
        return;
    const int cc = Rev2LinkProcessor::midiCcFor (target);
    const bool waiting = processor.getMidiLearnTarget() == target;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    menu.addSectionHeader (Rev2LinkProcessor::midiTargetName (target).toUpperCase() + (cc >= 0 ? "  (CC " + juce::String (cc) + ")" : juce::String()));
    menu.addItem (1, waiting ? "Stop waiting for a knob" : cc >= 0 ? "Map to a different knob" : "Map");
    menu.addItem (2, "Remove mapping", cc >= 0);
    menu.addItem (3, "Remove all mappings", Rev2LinkProcessor::midiMappingCount() > 0);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (control),
                        [safe = juce::Component::SafePointer<Rev2Panel> (this), target, waiting] (int choice)
    {
        if (safe == nullptr)
            return;
        auto& p = safe->processor;
        if (choice == 1)
        {
            safe->touchedAt = 0;   // the display shows what to do next
            if (waiting) p.cancelMidiLearn(); else p.startMidiLearn (target);
        }
        else if (choice == 2) { safe->touchedAt = 0; p.clearMidiMapping (target); }
        else if (choice == 3) { safe->touchedAt = 0; p.clearAllMidiMappings(); }
    });
}

void Rev2Panel::timerCallback()
{
    // Knobs moved from the controller, and a mapping being made or finished.
    if (const auto moves = processor.midiMoves.load(); moves != seenMidiMoves)
    {
        seenMidiMoves = moves;
        refreshAll();
    }
    if (const int learning = processor.getMidiLearnTarget(); learning != seenLearnTarget)
    {
        seenLearnTarget = learning;
        for (auto* c : controls)
            c->repaint();
        repaint (volumeLabel.getUnion (noiseLabel));
    }
    if (! noiseKnob.isMouseButtonDown() && std::abs ((float) noiseKnob.getValue() - processor.getNoise().get()) > 0.2f)
    {
        noiseKnob.setValue (processor.getNoise().get(), juce::dontSendNotification);
        repaint (noiseLabel);
    }
    if (! volumeKnob.isMouseButtonDown() && std::abs ((float) volumeKnob.getValue() - processor.getVolume().get()) > 0.04f)
    {
        volumeKnob.setValue (processor.getVolume().get(), juce::dontSendNotification);   // Logic's automation moves it
        repaint (volumeLabel);
    }
    if (setupOverlay->isVisible())
    {
        setupOverlay->repaint (meterArea.expanded (2));
        setupOverlay->repaint (fromRev2Area);
    }
    {
        using State = Rev2LinkProcessor::PrintState;
        const auto state = processor.getPrintState();
        const auto text = state == State::armed ? "ARMED" : state == State::recording ? "STOP" : "PRINT";
        if (printButton.getButtonText() != text)
            refreshPrint();
    }
    if (touchedAt != 0 && juce::Time::getMillisecondCounter() - touchedAt > 2500)
    {
        touchedAt = 0;
        repaint (displayArea);
    }
}

void Rev2Panel::paintSetup (juce::Graphics& g, juce::Rectangle<int>)
{
    g.setColour (legend);
    g.setFont (Rev2Look::legendFont());
    auto caption = [&g] (const juce::String& text, juce::Rectangle<int> above)
    {
        g.drawText (text, above.translated (0, -18).withHeight (16), juce::Justification::centredLeft);
    };
    caption ("MIDI OUT (TO REV2)", outPort.getBounds());
    caption ("MIDI IN (FROM REV2)", inPort.getBounds());
    caption ("CHANNEL", channelBox.getBounds());
    caption ("AUDIO IN (FROM REV2)", audioBox.getBounds());
    caption ("SOUND", soundBox.getBounds());

    auto below = [&g] (const juce::String& text, juce::Rectangle<int> r, int y)
    {
        g.drawFittedText (text, r.withY (y).withHeight (26).expanded (24, 0), juce::Justification::centredTop, 2);
    };
    const int y = latencyKnob.getBottom() + 4;
    below ("LATENCY " + juce::String (processor.getLatencyMs(), 1) + " MS", latencyKnob.getBounds(), y);
    below ("AUTO SET", measureButton.getBounds(), y);
    below ("INPUT", meterArea, y);
    g.setColour (dimLegend.brighter (0.2f));
    g.drawFittedText (processor.getLink().describeLastReceived(), fromRev2Area, juce::Justification::centredLeft, 2);
    // Beside each test button: what it does, or in red why the last press didn't start it.
    const auto beside = [this, &g] (const juce::Button& b, int run, const juce::String& text)
    {
        const auto note = processor.getCalibrationNote (run);
        g.setColour (note.isNotEmpty() ? led : dimLegend.brighter (0.2f));
        g.drawFittedText (note.isNotEmpty() ? note : text, b.getBounds().translated (b.getWidth() + 12, 0).withWidth (350),
                          juce::Justification::centredLeft, 2);
    };
    beside (calibrateButton, 0, "Plays about " + juce::String (juce::roundToInt (Rev2Calibrator::estimateMinutes()))
                                    + " minutes of test sounds on the Rev2 and records them, to tune the soft synth.");
    beside (extraButton, 1, "Plays about " + juce::String (juce::roundToInt (Rev2Calibrator::extraMinutes()))
                                + " minutes of the tests still missing. It loads its own patches, some from your presets, so just press it and leave the Rev2 alone.");
    g.setColour (dimLegend.brighter (0.2f));
    g.drawFittedText ("Plays one note on the Rev2 and sets the soft synth to the same level, and evens out the Rev2's left and right. Now: soft synth "
                          + juce::String (processor.getSoftTrimDb(), 1) + " dB, balance " + juce::String (processor.getBalanceDb(), 1) + " dB.",
                      matchButton.getBounds().translated (matchButton.getWidth() + 12, 0).withWidth (350),
                      juce::Justification::centredLeft, 2);

    const auto r = meterArea.toFloat();
    g.setColour (juce::Colours::black);
    g.fillRoundedRectangle (r, 2.0f);
    const auto level = juce::jlimit (0.0f, 1.0f, juce::Decibels::gainToDecibels (processor.inputLevel.load(), -60.0f) / 60.0f + 1.0f);
    g.setColour (level > 0.95f ? led : lcdText.withAlpha (0.85f));
    g.fillRoundedRectangle (r.withTrimmedTop (r.getHeight() * (1.0f - level)), 2.0f);
}

void Rev2Panel::paint (juce::Graphics& g)
{
    g.fillAll (panel);
    const auto paintVolumeLabel = [this, &g]
    {
        const auto db = volumeKnob.getValue();
        const int learning = processor.getMidiLearnTarget();
        g.setFont (Rev2Look::legendFont());
        g.setColour (learning == Rev2LinkProcessor::midiTargetVolume ? Rev2Colours::led : legend);
        g.drawFittedText (db <= -59.9 ? "OFF" : (db > 0.04 ? "+" : "") + juce::String (db, 1) + " DB", volumeLabel, juce::Justification::centredTop, 1);
        const auto nz = noiseKnob.getValue();
        g.setColour (learning == Rev2LinkProcessor::midiTargetNoise ? Rev2Colours::led : legend);
        g.drawFittedText (nz <= -39.9 ? "NOISE OFF" : "NOISE " + juce::String (nz > 0.2 ? "+" : "") + juce::String (juce::roundToInt (nz)), noiseLabel, juce::Justification::centredTop, 1);
    };

    // Wooden end cheeks
    for (auto side : { 0, panelWidth - cheek })
    {
        const auto r = juce::Rectangle<float> ((float) side, 0.0f, (float) cheek, (float) panelHeight);
        // 4x the panel's own size, so it stays sharp when the window is enlarged on a Retina screen.
        static const juce::Image woodL = Rev2Look::woodImage (cheek * 4, panelHeight * 4, 11);
        static const juce::Image woodR = Rev2Look::woodImage (cheek * 4, panelHeight * 4, 23);
        g.drawImage (side == 0 ? woodL : woodR, r, juce::RectanglePlacement::stretchToFit);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.drawVerticalLine (side == 0 ? cheek - 1 : side, 0.0f, (float) panelHeight);
    }

    // Sections: thin outline and a caption, as printed on the Rev2
    for (auto& s : sections)
    {
        if (s.title.isEmpty())
            continue;
        const auto r = s.bounds.toFloat();
        g.setColour (section);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (frame);
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
        g.setColour (legend);
        g.setFont (Rev2Look::legendFont (11.5f));
        g.drawText (s.title, s.bounds.withHeight (titleHeight + 4).withTrimmedTop (3), juce::Justification::centred);
    }

    // Name strip along the bottom edge
    {
        auto strip = juce::Rectangle<int> (cheek + margin + 6, panelHeight - 30, panelWidth - 2 * (cheek + margin + 6), 24);
        g.setColour (legend);
        g.setFont (Rev2Look::legendFont (17.0f).withExtraKerningFactor (0.22f));
        g.drawText ("PROPHET REV2", strip, juce::Justification::centredLeft);
        g.setColour (dimLegend);
        g.setFont (Rev2Look::legendFont (10.5f).withExtraKerningFactor (0.18f));
        g.drawText (juce::String ("REV2 LINK  V") + REV2_LINK_VERSION + "  (BUILT " + juce::String (rev2BuildStamp()).toUpperCase() + ")   /   NORCOAST AUDIO",
                    strip, juce::Justification::centredRight);
    }

    // Display
    {
        const auto r = displayArea.toFloat();
        g.setColour (lcdBack);
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (frame);
        g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);

        auto inner = displayArea.reduced (14, 9).withTrimmedRight (36);
        auto top = inner.removeFromTop (14);
        g.setFont (Rev2Look::legendFont (10.0f));
        g.setColour (dimLegend);
        g.drawText (juce::String ("LAYER ") + (layer == 0 ? "A" : "B"), top, juce::Justification::left);
        const bool online = processor.getLink().isOutputOpen();
        const bool soft = processor.softSynthActive;
        g.setColour (soft || online ? lcdText : led);
        g.drawText (soft ? "SOFT SYNTH" : online ? "ON-LINE" : "OFF-LINE", top, juce::Justification::right);

        const auto name = processor.getPatchName();
        g.setColour (lcdText);
        g.setFont (Rev2Look::legendFont (24.0f));
        g.drawFittedText (name.isNotEmpty() ? name : "No patch", inner.removeFromTop (34), juce::Justification::centredLeft, 1);

        g.setFont (Rev2Look::legendFont (11.0f));
        g.setColour (dimLegend.brighter (0.3f));
        const auto line = touchedAt != 0 ? (touchedLabel.toUpperCase() + "   " + touchedValue) : processor.getStatus();
        g.drawFittedText (line, inner, juce::Justification::centredLeft, 1);
    }
    paintVolumeLabel();
}

void Rev2Panel::resized() {}

void Rev2Panel::mouseUp (const juce::MouseEvent& e)
{
    if (displayArea.contains (e.getPosition()) && displayArea.contains (e.getMouseDownPosition()))
        presetsButton.triggerClick();
}

void Rev2Panel::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (displayArea.contains (e.getPosition()) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

//==============================================================================
Rev2LinkEditor::Rev2LinkEditor (Rev2LinkProcessor& p)
    : AudioProcessorEditor (p), proc (p), panel (p)
{
    addAndMakeVisible (panel);
    setResizable (true, true);
    setResizeLimits (Rev2Panel::panelWidth / 2, Rev2Panel::panelHeight / 2,
                     Rev2Panel::panelWidth * 2, Rev2Panel::panelHeight * 2);
    getConstrainer()->setFixedAspectRatio ((double) Rev2Panel::panelWidth / Rev2Panel::panelHeight);
    setLookAndFeel (&panel.getLookAndFeel());   // the resize grip, drawn to sit on the wood
    setSize (Rev2Panel::panelWidth * 9 / 10, Rev2Panel::panelHeight * 9 / 10);

    stopButtonsTakingKeys (*this);
}

Rev2LinkEditor::~Rev2LinkEditor() { setLookAndFeel (nullptr); }

void Rev2LinkEditor::resized()
{
    const auto scale = (float) getWidth() / (float) Rev2Panel::panelWidth;
    panel.setTransform (juce::AffineTransform::scale (scale));
}

void Rev2Panel::showPresetsForScreenshot (int question)
{
    presetsButton.onClick();
    if (auto* browser = dynamic_cast<PresetBrowser*> (presetOverlay.get()))
        browser->askForScreenshot (question);
}
