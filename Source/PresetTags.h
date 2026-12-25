#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Sound types, favourites and filters for the preset browser.
// The same file is used by Rev2 Link, Phatty Link and Virus Link, so it knows nothing
// about any one synth: each plugin can pass its own guess from the patch data.
//
// Types come from, in order: what Tim set by hand (saved in "Preset Tags.json" in the
// preset folder), the preset's name (codes like "BA", "PD", "PLK" or words like
// "Bass", "Piano"), then the plugin's guess from the patch itself.
namespace PresetTags
{
    enum Type { untyped = 0, pad, pluck, bass, lead, keys, arp, chord, fx, numTypes };

    inline const char* typeName (int t)
    {
        static const char* names[] = { "OTHER", "PAD", "PLUCK", "BASS", "LEAD", "KEYS", "ARP", "CHORD", "FX" };
        return juce::isPositiveAndBelow (t, (int) numTypes) ? names[t] : names[0];
    }

    inline int typeFromName (const juce::String& s)
    {
        for (int t = 0; t < numTypes; ++t)
            if (s.equalsIgnoreCase (typeName (t)))
                return t;
        return untyped;
    }

    // Short codes that preset makers put in front of names, and whole words.
    inline int typeForWord (const juce::String& upper)
    {
        static const std::map<juce::String, int> words = []
        {
            std::map<juce::String, int> m;
            auto add = [&m] (int t, std::initializer_list<const char*> list) { for (auto* w : list) m[w] = t; };
            add (bass,  { "BA", "BS", "BASS", "BASSES", "BASSLINE", "SUB", "SUBBASS", "808", "REESE", "BAS" });
            add (lead,  { "LD", "LEAD", "LEADS", "SOLO", "BRASS", "BR", "HOOK", "LEED" });
            add (pad,   { "PD", "PAD", "PADS", "ATM", "ATMO", "ATMOS", "ATMOSPHERE", "AMB", "AMBIENT", "STR", "ST", "STRING",
                          "STRINGS", "DRONE", "TX", "TEXTURE", "CHOIR", "VOX", "VOICE", "VOICES", "SWELL", "WASH", "SOUNDSCAPE" });
            add (pluck, { "PL", "PLK", "PLUCK", "PLUCKS", "BELL", "BELLS", "MALLET", "MALLETS", "HARP", "MARIMBA", "KALIMBA", "PIZZ" });
            add (keys,  { "KS", "KY", "KEY", "KEYS", "KB", "PIANO", "PNO", "EP", "RHODES", "ORGAN", "ORG", "CLAV", "WURLI", "HARPSI" });
            add (arp,   { "AR", "ARP", "ARPS", "ARPEGGIO", "SQ", "SEQ", "SEQUENCE", "SEQUENCED", "ARPEGGIATED" });
            add (chord, { "STB", "STAB", "STABS", "CHD", "CHORD", "CHORDS", "CH" });
            add (fx,    { "FX", "SFX", "DR", "DRUM", "DRUMS", "PERC", "NOISE", "RISER", "RISE", "SWEEP", "HIT", "IMPACT",
                          "KICK", "SNARE", "HH", "HAT", "ZAP", "LASER", "SIREN", "WIND", "DOWNLIFTER", "UPLIFTER", "WHOOSH" });
            return m;
        }();
        const auto it = words.find (upper);
        return it != words.end() ? it->second : untyped;
    }

    // From the name alone. Codes in capitals are read first, left to right ("AML Divine BA
    // Rolling", "PD Moody"); then whole words from the end, since the sound is usually
    // the last word ("Warm Pad", "Pluck Bass", "Sub Kick"). "Back to the Future" stays untyped.
    inline int guessFromName (const juce::String& name)
    {
        juce::StringArray tokens;
        tokens.addTokens (name, " _-.:/()[]+,", "");
        tokens.removeEmptyStrings();
        for (auto& token : tokens)
            if (token.length() <= 3 && token == token.toUpperCase() && token.containsAnyOf ("ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
                if (const auto t = typeForWord (token); t != untyped)
                    return t;
        for (int i = tokens.size(); --i >= 0;)
            if (tokens[i].length() >= 3 || (i == tokens.size() - 1 && i > 0))   // "Uplift Ld"
                if (const auto t = typeForWord (tokens[i].toUpperCase()); t != untyped)
                    return t;
        // Words run together, like "SubBass" or "DreamPad"
        const auto upper = name.toUpperCase();
        for (auto [word, t] : std::initializer_list<std::pair<const char*, int>> {
                 { "BASS", bass }, { "LEAD", lead }, { "PAD", pad }, { "PLUCK", pluck }, { "PIANO", keys }, { "ORGAN", keys },
                 { "KEYS", keys }, { "ARP", arp }, { "STAB", chord }, { "CHORD", chord }, { "STRING", pad }, { "BELL", pluck } })
            if (upper.contains (word))
                return t;
        return untyped;
    }

    //==========================================================================
    // Tim's own types and favourites, kept beside the presets so every instance sees them.
    class Store
    {
    public:
        static juce::String keyFor (const juce::String& source, const juce::String& name) { return source + "|" + name; }

        void load (const juce::File& presetFolder)
        {
            file = presetFolder.isDirectory() ? presetFolder.getChildFile ("Preset Tags.json") : juce::File();
            read();
        }

    private:
        void read()
        {
            types.clear();
            favourites.clear();
            hidden.clear();
            damaged = false;
            if (! file.existsAsFile())
                return;
            const auto json = juce::JSON::parse (file);
            damaged = json.getDynamicObject() == nullptr;
            if (auto* obj = json.getDynamicObject())
                for (auto& prop : obj->getProperties())
                {
                    const auto key = prop.name.toString();
                    if (auto* entry = prop.value.getDynamicObject())
                    {
                        if (entry->hasProperty ("type"))
                            types[key] = typeFromName (entry->getProperty ("type").toString());
                        if ((bool) entry->getProperty ("fav"))
                            favourites.insert (key);
                        if ((bool) entry->getProperty ("hidden"))
                            hidden.insert (key);
                    }
                }
        }

    public:
        // -1 if Tim hasn't set one
        int typeFor (const juce::String& key) const
        {
            const auto it = types.find (key);
            return it != types.end() ? it->second : -1;
        }
        bool isFavourite (const juce::String& key) const { return favourites.count (key) > 0; }
        // Hidden: "deleted" from the browser without touching the bank file it lives in.
        bool isHidden (const juce::String& key) const { return hidden.count (key) > 0; }
        int hiddenCount() const { return (int) hidden.size(); }

        // Each change starts from the file as it is now: the plugin on another track may have added to it.
        void setType (const juce::String& key, int type) { read(); if (type < 0) types.erase (key); else types[key] = type; save(); }
        void setFavourite (const juce::String& key, bool on) { read(); if (on) favourites.insert (key); else favourites.erase (key); save(); }
        void setHidden (const juce::String& key, bool on) { read(); if (on) hidden.insert (key); else hidden.erase (key); save(); }
        void forget (const juce::String& key) { read(); types.erase (key); favourites.erase (key); hidden.erase (key); save(); }

    private:
        void save()
        {
            if (file == juce::File())
                return;
            // A file that can't be read is kept, not written over: it may hold every favourite there is.
            if (damaged && ! file.copyFileTo (file.getNonexistentSibling()))
                return;
            damaged = false;
            auto* root = new juce::DynamicObject();
            std::set<juce::String> keys (favourites);
            keys.insert (hidden.begin(), hidden.end());
            for (auto& [k, t] : types)
                keys.insert (k);
            for (auto& k : keys)
            {
                auto* entry = new juce::DynamicObject();
                if (const auto t = typeFor (k); t >= 0)
                    entry->setProperty ("type", juce::String (typeName (t)));
                if (isFavourite (k))
                    entry->setProperty ("fav", true);
                if (isHidden (k))
                    entry->setProperty ("hidden", true);
                root->setProperty (k, juce::var (entry));
            }
            file.replaceWithText (juce::JSON::toString (juce::var (root)));
        }

        juce::File file;
        std::map<juce::String, int> types;
        std::set<juce::String> favourites, hidden;
        bool damaged = false;
    };

    //==========================================================================
    // What the browser is showing. Kept by the processor so it survives closing the
    // browser, and so the panel's < > buttons step through the same list.
    struct Filter
    {
        juce::String search, bank;      // bank: empty = all banks
        int type = -1;                  // -1 = all types
        bool favouritesOnly = false;
        int sortColumn = 0;             // 0 = library order, 1 = name, 2 = type, 3 = bank
        bool sortDescending = false;
        bool showHidden = false;        // presets "deleted" from inside a bank file
    };

    struct Colours { juce::Colour text, dim, on, frame, back, onText = juce::Colours::white; };
    using FontFn = std::function<juce::Font (float)>;

    //==========================================================================
    // Filtering, shared by every plugin. Presets need .name and .bank.
    template <typename Presets, typename TypeOf, typename FavOf, typename HiddenOf>
    std::vector<int> filter (const Presets& presets, const Filter& f, TypeOf typeOf, FavOf isFav, HiddenOf isHidden)
    {
        std::vector<int> rows;
        juce::StringArray words;
        words.addTokens (f.search.trim(), " ", "\"");
        words.removeEmptyStrings();
        for (int i = 0; i < (int) presets.size(); ++i)
        {
            const auto& p = presets[(size_t) i];
            if (! f.showHidden && isHidden (i))
                continue;
            if (f.bank.isNotEmpty() && p.bank != f.bank && ! p.bank.startsWith (f.bank + "/"))
                continue;
            const auto type = typeOf (i);
            if (f.type >= 0 && type != f.type)
                continue;
            if (f.favouritesOnly && ! isFav (i))
                continue;
            // Every word must match the name, the bank or the type ("cercle pad", "warm bass").
            bool match = true;
            for (auto& w : words)
                if (! (p.name.containsIgnoreCase (w) || p.bank.containsIgnoreCase (w) || juce::String (typeName (type)).equalsIgnoreCase (w)))
                {
                    match = false;
                    break;
                }
            if (match)
                rows.push_back (i);
        }
        if (f.sortColumn > 0)
            std::stable_sort (rows.begin(), rows.end(), [&] (int a, int b)
            {
                const auto& pa = presets[(size_t) a];
                const auto& pb = presets[(size_t) b];
                int c = 0;
                if (f.sortColumn == 1)       c = pa.name.compareIgnoreCase (pb.name);
                else if (f.sortColumn == 2)  c = juce::String (typeName (typeOf (a))).compare (typeName (typeOf (b)));
                else                         c = pa.bank.compareNatural (pb.bank);
                return f.sortDescending ? c > 0 : c < 0;
            });
        else if (f.sortDescending)
            std::reverse (rows.begin(), rows.end());
        return rows;
    }

    template <typename Presets, typename TypeOf, typename FavOf>
    std::vector<int> filter (const Presets& presets, const Filter& f, TypeOf typeOf, FavOf isFav)
    {
        return filter (presets, f, typeOf, isFav, [] (int) { return false; });
    }

    template <typename Presets>
    juce::StringArray banks (const Presets& presets)
    {
        juce::StringArray result;
        for (auto& p : presets)
            if (result.isEmpty() || result[result.size() - 1] != p.bank)
                result.addIfNotAlreadyThere (p.bank);
        return result;
    }

    // Next or previous in the filtered list (all presets if the filter hides everything).
    inline int step (std::vector<int> rows, int total, int current, int delta)
    {
        if (total <= 0)
            return -1;
        if (rows.empty())
            for (int i = 0; i < total; ++i)
                rows.push_back (i);
        const int n = (int) rows.size();
        const auto it = std::find (rows.begin(), rows.end(), current);
        const int pos = it != rows.end() ? (int) (it - rows.begin()) : (delta > 0 ? -1 : 0);
        return rows[(size_t) (((pos + delta) % n + n) % n)];
    }

    // Banks in the preset folder itself first, then each subfolder in turn, in natural order.
    inline void sortFiles (juce::Array<juce::File>& files, const juce::File& folder)
    {
        std::sort (files.begin(), files.end(), [&folder] (const juce::File& a, const juce::File& b)
        {
            const auto ra = a.getRelativePathFrom (folder), rb = b.getRelativePathFrom (folder);
            const bool topA = ! ra.containsChar (juce::File::getSeparatorChar()), topB = ! rb.containsChar (juce::File::getSeparatorChar());
            if (topA != topB)
                return topA;
            return ra.compareNatural (rb) < 0;
        });
    }

    inline juce::String bankName (const juce::File& file, const juce::File& folder)
    {
        return file.getRelativePathFrom (folder).upToLastOccurrenceOf (".", false, false).replaceCharacter ('\\', '/');
    }

    //==========================================================================
    // A list driven by callbacks, so one component can own several lists.
    struct ListModel : public juce::ListBoxModel
    {
        std::function<int()> rows;
        std::function<void (int, juce::Graphics&, int, int, bool)> paint;
        std::function<void (int, const juce::MouseEvent&)> clicked, doubleClicked;
        std::function<void (int)> selected;
        std::function<void()> returnKey;
        std::function<void (int)> deleteKey;

        int getNumRows() override { return rows ? rows() : 0; }
        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override { if (paint) paint (row, g, w, h, sel); }
        void listBoxItemClicked (int row, const juce::MouseEvent& e) override { if (clicked) clicked (row, e); }
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent& e) override { if (doubleClicked) doubleClicked (row, e); }
        void selectedRowsChanged (int row) override { if (selected) selected (row); }
        void returnKeyPressed (int) override { if (returnKey) returnKey(); }
        void deleteKeyPressed (int row) override { if (deleteKey) deleteKey (row); }
    };

    //==========================================================================
    // The preset library, laid out the way Serum 2's works: a sidebar on the left (All,
    // Favourites, sound types, then folders and banks), a sortable table on the right,
    // search, SAVE AS and a MENU along the top, and CANCEL / DONE along the bottom.
    //
    // Click a preset to hear it, double-click or Return to load it and close, Esc or
    // CANCEL to go back to the sound you had when the browser opened.
    //
    // Proc needs the preset calls that Rev2 Link's processor has.
    template <typename Proc>
    class Browser : public juce::Component
    {
    public:
        Browser (Proc& p, Colours c, FontFn fontFn)
            : proc (p), colours (c), font (fontFn)
        {
            proc.browserRemember();
            setWantsKeyboardFocus (true);

            for (auto* e : { &search, &nameBox })
            {
                e->setFont (font (12.0f));
                e->setColour (juce::TextEditor::backgroundColourId, colours.back);
                e->setColour (juce::TextEditor::textColourId, colours.text);
                e->setColour (juce::TextEditor::outlineColourId, colours.frame);
                e->setColour (juce::TextEditor::focusedOutlineColourId, colours.text.withAlpha (0.5f));
                e->onEscapeKey = [this] { if (saving) showSave (false); else table.grabKeyboardFocus(); };
            }
            search.setTextToShowWhenEmpty ("Search names, banks or types", colours.dim);
            search.setText (proc.getBrowseFilter().search, juce::dontSendNotification);
            search.onTextChange = [this] { auto f = proc.getBrowseFilter(); f.search = search.getText(); setFilter (f); };
            search.onReturnKey = [this] { table.grabKeyboardFocus(); };
            nameBox.setTextToShowWhenEmpty ("Name for this sound", colours.dim);
            nameBox.onReturnKey = [this] { save(); };

            typeBox.setColour (juce::ComboBox::backgroundColourId, colours.back);
            typeBox.setColour (juce::ComboBox::outlineColourId, colours.frame);
            typeBox.setColour (juce::ComboBox::textColourId, colours.text);
            typeBox.setColour (juce::ComboBox::arrowColourId, colours.dim);
            for (int t = 1; t <= numTypes; ++t)
                typeBox.addItem (typeName (t % numTypes), t % numTypes + 1);   // OTHER last

            for (auto* l : { &countLabel, &saveLabel })
            {
                l->setFont (font (10.0f));
                l->setColour (juce::Label::textColourId, colours.dim);
            }
            saveLabel.setText ("SAVE AS", juce::dontSendNotification);

            for (auto* l : { &sidebar, &table })
            {
                l->setColour (juce::ListBox::backgroundColourId, colours.back);
                l->setColour (juce::ListBox::outlineColourId, colours.frame);
                l->setOutlineThickness (1);
            }
            sidebar.setRowHeight (22);
            table.setRowHeight (24);

            sideModel.rows = [this] { return (int) side.size(); };
            sideModel.paint = [this] (int row, juce::Graphics& g, int w, int h, bool) { paintSide (row, g, w, h); };
            sideModel.clicked = [this] (int row, const juce::MouseEvent&) { sideClicked (row); };
            sidebar.setModel (&sideModel);

            tableModel.rows = [this] { return (int) rows.size(); };
            tableModel.paint = [this] (int row, juce::Graphics& g, int w, int h, bool sel) { paintRow (row, g, w, h, sel); };
            tableModel.clicked = [this] (int row, const juce::MouseEvent& e) { rowClicked (row, e); };
            tableModel.doubleClicked = [this] (int row, const juce::MouseEvent& e) { if (e.x >= starWidth) { audition (row); done(); } };
            tableModel.selected = [this] (int row) { audition (row); };
            tableModel.returnKey = [this] { done(); };
            tableModel.deleteKey = [this] (int row)
            {
                if (onDeleteKey && ! barShowing && juce::isPositiveAndBelow (row, (int) rows.size()))
                    onDeleteKey (rows[(size_t) row]);
            };
            table.setModel (&tableModel);

            saveAsButton.onClick = [this] { showSave (true); };
            menuButton.onClick = [this] { showMenu(); };
            closeButton.onClick = [this] { done(); };
            doneButton.onClick = [this] { done(); };
            cancelButton.onClick = [this] { cancel(); };
            randomButton.onClick = [this] { proc.loadRandomPreset(); loaded(); rebuild(); };
            saveButton.onClick = [this] { save(); };
            saveCancelButton.onClick = [this] { showSave (false); };
            barButton.onClick = [this]
            {
                const auto action = barAction;
                const int a = barBoxA.getSelectedItemIndex(), b = barBoxB.getSelectedItemIndex();
                hideBar();
                if (action)
                    action (a, b);
            };
            barBackButton.onClick = [this]
            {
                const auto back = barBack;
                hideBar();
                if (back)
                    back();
            };
            for (auto* box : { &barBoxA, &barBoxB })
            {
                box->setColour (juce::ComboBox::backgroundColourId, colours.back);
                box->setColour (juce::ComboBox::outlineColourId, colours.frame);
                box->setColour (juce::ComboBox::textColourId, colours.text);
                box->setColour (juce::ComboBox::arrowColourId, colours.dim);
            }
            barLabel.setFont (font (11.0f));
            barLabel.setColour (juce::Label::textColourId, colours.text);
            barLabel.setMinimumHorizontalScale (0.7f);
            cancelButton.setTooltip ("Close and go back to the sound you had before opening the presets");
            doneButton.setTooltip ("Close and keep the sound you're hearing");

            for (juce::Component* comp : std::initializer_list<juce::Component*> { &search, &saveAsButton, &menuButton, &closeButton, &sidebar, &table,
                                                                                  &countLabel, &randomButton, &cancelButton, &doneButton,
                                                                                  &saveLabel, &nameBox, &typeBox, &saveButton, &saveCancelButton,
                                                                                  &barLabel, &barBoxA, &barBoxB, &barButton, &barBackButton })
                addChildComponent (comp);
            // Buttons never keep the keyboard, or Enter in the host would press them again.
            for (auto* b : { &saveAsButton, &menuButton, &closeButton, &randomButton, &cancelButton, &doneButton, &saveButton, &saveCancelButton,
                             &barButton, &barBackButton })
            {
                b->setWantsKeyboardFocus (false);
                b->setMouseClickGrabsKeyboardFocus (false);
            }
            showSave (false);
        }

        std::function<void()> onClose;      // the plugin closes the browser
        std::function<void()> onLoaded;     // after a preset is auditioned from here
        std::function<void (const juce::String&)> onError;
        // The plugin's own jobs for the MENU (choose folder, copy from synth...)
        std::vector<std::pair<juce::String, std::function<void()>>> menuItems;
        std::function<void()> beforeMenu;   // a chance to bring menuItems up to date
        juce::String title { "PRESETS" };

        // Optional extras, set by plugins that have them.
        // Hidden presets ("deleted" from inside a bank file) and the Delete key:
        std::function<bool (int index)> isHidden;
        std::function<void (int index)> onDeleteKey;
        // The plugin's own right-click entries: add them with ids from 1000, then be told which was picked.
        std::function<void (juce::PopupMenu&, int index)> addRowItems;
        std::function<void (int id, int index)> rowItemChosen;

        // A question or a progress line in place of the bottom row: some text, up to two
        // pickers, a button that does it and one that backs out. Nothing happens without the button.
        void showBar (const juce::String& text, const juce::String& actionText, std::function<void (int, int)> action,
                      const juce::StringArray& choicesA = {}, const juce::StringArray& choicesB = {},
                      const juce::String& backText = "BACK", std::function<void()> back = nullptr)
        {
            saving = false;
            barShowing = true;
            barAction = std::move (action);
            barBack = std::move (back);
            barLabel.setText (text, juce::dontSendNotification);
            barButton.setButtonText (actionText);
            barBackButton.setButtonText (backText);
            barBoxA.clear (juce::dontSendNotification);
            barBoxA.addItemList (choicesA, 1);
            barBoxA.setSelectedItemIndex (0, juce::dontSendNotification);
            barBoxB.clear (juce::dontSendNotification);
            barBoxB.addItemList (choicesB, 1);
            barBoxB.setSelectedItemIndex (0, juce::dontSendNotification);
            layoutBar();
            updateFooter();
        }
        void setBarText (const juce::String& text) { barLabel.setText (text, juce::dontSendNotification); }
        void setBarChoice (int a, int b) { barBoxA.setSelectedItemIndex (a, juce::dontSendNotification); barBoxB.setSelectedItemIndex (b, juce::dontSendNotification); }
        bool isBarShowing() const { return barShowing; }
        void hideBar()
        {
            barShowing = false;
            barAction = nullptr;
            barBack = nullptr;
            updateFooter();
        }

        void resized() override
        {
            auto r = getLocalBounds();
            auto top = r.removeFromTop (28);
            closeButton.setBounds (top.removeFromRight (34));
            top.removeFromRight (8);
            menuButton.setBounds (top.removeFromRight (70));
            top.removeFromRight (8);
            saveAsButton.setBounds (top.removeFromRight (90));
            top.removeFromRight (12);
            titleArea = top.removeFromLeft (sidebarWidth);
            top.removeFromLeft (8);
            search.setBounds (top);
            r.removeFromTop (8);

            auto bottom = r.removeFromBottom (28);
            r.removeFromBottom (8);
            footer = bottom;
            doneButton.setBounds (bottom.removeFromRight (90));
            bottom.removeFromRight (8);
            cancelButton.setBounds (bottom.removeFromRight (90));
            bottom.removeFromRight (16);
            randomButton.setBounds (bottom.removeFromRight (90));
            bottom.removeFromRight (8);
            countLabel.setBounds (bottom);

            auto saveRow = footer;
            saveLabel.setBounds (saveRow.removeFromLeft (60));
            saveCancelButton.setBounds (saveRow.removeFromRight (90));
            saveRow.removeFromRight (8);
            saveButton.setBounds (saveRow.removeFromRight (90));
            saveRow.removeFromRight (8);
            typeBox.setBounds (saveRow.removeFromRight (110));
            saveRow.removeFromRight (8);
            nameBox.setBounds (saveRow);
            layoutBar();

            sidebar.setBounds (r.removeFromLeft (sidebarWidth));
            r.removeFromLeft (8);
            headerArea = r.removeFromTop (22);
            table.setBounds (r);
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (colours.text);
            g.setFont (font (13.0f));
            g.drawText (title, titleArea, juce::Justification::centredLeft);

            // Column headings: click to sort
            g.setColour (colours.back);
            g.fillRect (headerArea);
            g.setColour (colours.frame);
            g.drawRect (headerArea);
            const auto& f = proc.getBrowseFilter();
            for (int col = 1; col <= 3; ++col)
            {
                const auto r = columnBounds (col, headerArea.getWidth(), headerArea.getHeight()).translated (headerArea.getX(), headerArea.getY());
                const bool on = f.sortColumn == col;
                g.setColour (on ? colours.text : colours.dim);
                g.setFont (font (10.0f));
                static const char* names[] = { "", "NAME", "TYPE", "BANK" };
                g.drawText (juce::String (names[col]) + (on ? (f.sortDescending ? juce::String (juce::CharPointer_UTF8 ("  \xe2\x96\xbc")) : juce::String (juce::CharPointer_UTF8 ("  \xe2\x96\xb2"))) : juce::String()),
                            r, juce::Justification::centredLeft);
            }
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! headerArea.contains (e.getPosition()))
                return;
            const auto x = e.x - headerArea.getX();
            for (int col = 1; col <= 3; ++col)
            {
                const auto r = columnBounds (col, headerArea.getWidth(), headerArea.getHeight());
                if (x >= r.getX() && x < r.getRight())
                {
                    // name up, name down, then back to library order
                    auto f = proc.getBrowseFilter();
                    if (f.sortColumn != col)      { f.sortColumn = col; f.sortDescending = false; }
                    else if (! f.sortDescending)  f.sortDescending = true;
                    else                          { f.sortColumn = 0; f.sortDescending = false; }
                    setFilter (f);
                    return;
                }
            }
        }

        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress::escapeKey)
            {
                if (barShowing)   barBackButton.triggerClick();
                else if (saving)  showSave (false);
                else              cancel();
                return true;
            }
            return false;
        }

        void setFolderText (const juce::String& text) { folderText = text; }

        void rebuild()
        {
            auto& f = proc.getBrowseFilter();
            const auto typeOf = [this] (int i) { return proc.presetType (i); };
            const auto favOf = [this] (int i) { return proc.isFavourite (i); };
            const auto hiddenOf = [this] (int i) { return isHidden && isHidden (i); };

            // A bank that has gone (folder changed) can't stay selected.
            const auto banksNow = proc.getBanks();
            if (f.bank.isNotEmpty())
            {
                bool found = false;
                for (auto& b : banksNow)
                    found = found || b == f.bank || b.startsWith (f.bank + "/");
                if (! found)
                {
                    auto cleared = f;
                    cleared.bank = {};
                    proc.setBrowseFilter (cleared);
                }
            }

            // Sidebar counts: each section counts what the other filters leave.
            auto noType = proc.getBrowseFilter();
            noType.type = -1;
            noType.favouritesOnly = false;
            noType.sortColumn = 0;
            const auto forTypes = filter (proc.getPresets(), noType, typeOf, favOf, hiddenOf);
            std::array<int, numTypes> typeCounts {};
            int favCount = 0;
            for (auto i : forTypes)
            {
                ++typeCounts[(size_t) proc.presetType (i)];
                if (proc.isFavourite (i))
                    ++favCount;
            }
            auto noBank = proc.getBrowseFilter();
            noBank.bank = {};
            noBank.sortColumn = 0;
            std::map<juce::String, int> bankCounts;
            for (auto i : filter (proc.getPresets(), noBank, typeOf, favOf, hiddenOf))
                ++bankCounts[proc.getPresets()[(size_t) i].bank];

            side.clear();
            side.push_back ({ SideRow::all, "All presets", {}, (int) forTypes.size(), 0 });
            side.push_back ({ SideRow::favourites, juce::String (juce::CharPointer_UTF8 ("\xe2\x98\x85  Favourites")), {}, favCount, 0 });
            side.push_back ({ SideRow::heading, "TYPE", {}, 0, 0 });
            for (int t = 1; t <= numTypes; ++t)
            {
                const int type = t % numTypes; // OTHER last
                const auto word = juce::String (typeName (type));
                side.push_back ({ SideRow::type, type == fx ? word : word.substring (0, 1) + word.substring (1).toLowerCase(), {}, typeCounts[(size_t) type], type });
            }
            side.push_back ({ SideRow::heading, "BANKS", {}, 0, 0 });
            juce::String lastFolder;
            for (auto& b : banksNow)
            {
                const auto folderName = b.containsChar ('/') ? b.upToLastOccurrenceOf ("/", false, false) : juce::String();
                if (folderName != lastFolder && folderName.isNotEmpty())
                {
                    int total = 0;
                    for (auto& [name, n] : bankCounts)
                        if (name.startsWith (folderName + "/"))
                            total += n;
                    side.push_back ({ SideRow::bank, folderName, folderName, total, 0 });
                }
                lastFolder = folderName;
                side.push_back ({ SideRow::bank, b.fromLastOccurrenceOf ("/", false, false), b, bankCounts[b], folderName.isNotEmpty() ? 1 : 0 });
            }
            sidebar.updateContent();
            sidebar.repaint();

            rows = proc.filteredPresets();
            countLabel.setText (juce::String ((int) rows.size()) + " of " + juce::String ((int) proc.getPresets().size()) + " presets"
                                    + (folderText.isNotEmpty() ? "     " + folderText : juce::String()), juce::dontSendNotification);
            table.updateContent();
            const auto it = std::find (rows.begin(), rows.end(), proc.getCurrentPreset());
            ignoreSelection = true;
            if (it != rows.end())
                table.selectRow ((int) (it - rows.begin()), true, false);
            else
                table.deselectAllRows();
            ignoreSelection = false;
            table.repaint();
            repaint (headerArea);
        }

    private:
        struct SideRow
        {
            enum Kind { all, favourites, heading, type, bank };
            Kind kind;
            juce::String text, value;
            int count, number;      // number: the type, or the indent of a bank
        };

        static constexpr int starWidth = 26, sidebarWidth = 210;

        // 0 = star, 1 = name, 2 = type, 3 = bank
        static juce::Rectangle<int> columnBounds (int col, int w, int h)
        {
            const int typeW = 70, nameW = juce::jmax (120, (w - starWidth - typeW) * 55 / 100);
            if (col == 0) return { 0, 0, starWidth, h };
            if (col == 1) return { starWidth + 2, 0, nameW - 2, h };
            if (col == 2) return { starWidth + nameW + 6, 0, typeW - 12, h };
            return { starWidth + nameW + typeW + 4, 0, w - starWidth - nameW - typeW - 18, h };
        }

        void setFilter (const Filter& f)
        {
            proc.setBrowseFilter (f);
            rebuild();
        }

        bool sideIsOn (const SideRow& r) const
        {
            const auto& f = proc.getBrowseFilter();
            switch (r.kind)
            {
                case SideRow::all:        return f.type < 0 && ! f.favouritesOnly && f.bank.isEmpty();
                case SideRow::favourites: return f.favouritesOnly;
                case SideRow::type:       return f.type == r.number;
                case SideRow::bank:       return f.bank == r.value;
                case SideRow::heading:    break;
            }
            return false;
        }

        void paintSide (int row, juce::Graphics& g, int w, int h)
        {
            if (! juce::isPositiveAndBelow (row, (int) side.size()))
                return;
            const auto& r = side[(size_t) row];
            if (r.kind == SideRow::heading)
            {
                g.setColour (colours.dim);
                g.setFont (font (9.5f));
                g.drawText (r.text, 10, 4, w - 20, h - 4, juce::Justification::centredLeft);
                g.setColour (colours.frame);
                g.drawHorizontalLine (h - 1, 10.0f, (float) w - 10.0f);
                return;
            }
            const bool on = sideIsOn (r);
            if (on)
            {
                g.setColour (colours.on);
                g.fillRoundedRectangle (juce::Rectangle<int> (4, 1, w - 8, h - 2).toFloat(), 3.0f);
            }
            const int indent = 12 + (r.kind == SideRow::bank ? r.number * 12 : 0);
            g.setColour (on ? colours.onText : (r.count == 0 ? colours.dim.withAlpha (0.55f) : colours.text));
            g.setFont (font (11.5f));
            g.drawText (r.text, indent, 0, w - indent - 44, h, juce::Justification::centredLeft);
            g.setColour (on ? colours.onText.withAlpha (0.8f) : colours.dim);
            g.setFont (font (9.5f));
            g.drawText (juce::String (r.count), w - 46, 0, 36, h, juce::Justification::centredRight);
        }

        void sideClicked (int row)
        {
            if (! juce::isPositiveAndBelow (row, (int) side.size()))
                return;
            const auto& r = side[(size_t) row];
            auto f = proc.getBrowseFilter();
            switch (r.kind)
            {
                case SideRow::all:        f.type = -1; f.favouritesOnly = false; f.bank = {}; break;
                case SideRow::favourites: f.favouritesOnly = ! f.favouritesOnly; break;
                case SideRow::type:       f.type = (f.type == r.number) ? -1 : r.number; break;
                case SideRow::bank:       f.bank = (f.bank == r.value) ? juce::String() : r.value; break;
                case SideRow::heading:    return;
            }
            setFilter (f);
        }

        void paintRow (int row, juce::Graphics& g, int w, int h, bool selected)
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;
            const auto index = rows[(size_t) row];
            const auto& p = proc.getPresets()[(size_t) index];
            if (selected)
            {
                g.setColour (colours.on);
                g.fillRect (0, 0, w, h);
            }
            else if (row % 2 == 1)
            {
                g.setColour (colours.text.withAlpha (0.035f));
                g.fillRect (0, 0, w, h);
            }
            const bool fav = proc.isFavourite (index);
            g.setColour (fav ? (selected ? colours.onText : colours.on) : (selected ? colours.onText.withAlpha (0.5f) : colours.dim.withAlpha (0.45f)));
            g.setFont (juce::Font (juce::FontOptions (15.0f)));
            g.drawText (juce::String (juce::CharPointer_UTF8 (fav ? "\xe2\x98\x85" : "\xe2\x98\x86")), columnBounds (0, w, h), juce::Justification::centred);

            const bool gone = isHidden && isHidden (index);
            g.setColour ((selected ? colours.onText : colours.text).withMultipliedAlpha (gone ? 0.45f : 1.0f));
            g.setFont (font (12.0f));
            g.drawText (gone ? p.name + "  (hidden)" : p.name, columnBounds (1, w, h), juce::Justification::centredLeft);

            const auto type = proc.presetType (index);
            if (type != untyped)
            {
                const auto badge = columnBounds (2, w, h).reduced (0, 4);
                g.setColour (selected ? colours.onText.withAlpha (0.25f) : colours.frame);
                g.fillRoundedRectangle (badge.toFloat(), 3.0f);
                g.setColour (selected ? colours.onText : colours.text.withAlpha (0.85f));
                g.setFont (font (9.0f));
                g.drawText (typeName (type), badge, juce::Justification::centred);
            }
            g.setColour (selected ? colours.onText.withAlpha (0.75f) : colours.dim);
            g.setFont (font (10.0f));
            g.drawText (p.source, columnBounds (3, w, h), juce::Justification::centredLeft);
        }

        void rowClicked (int row, const juce::MouseEvent& e)
        {
            if (! juce::isPositiveAndBelow (row, (int) rows.size()))
                return;
            const auto index = rows[(size_t) row];
            if (e.mods.isPopupMenu())
            {
                juce::PopupMenu menu;
                menu.addItem (1, proc.isFavourite (index) ? "Remove from favourites" : "Add to favourites");
                menu.addSeparator();
                menu.addSectionHeader ("Sound type");
                const auto current = proc.presetType (index);
                for (int t = 1; t <= numTypes; ++t)
                {
                    const int type = t % numTypes; // OTHER last
                    menu.addItem (100 + type, typeName (type), true, current == type);
                }
                if (addRowItems)
                {
                    menu.addSeparator();
                    addRowItems (menu, index);
                }
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&table).withMousePosition(),
                                    [safe = juce::Component::SafePointer<Browser> (this), index] (int result)
                                    {
                                        if (safe == nullptr || result == 0)
                                            return;
                                        if (result >= 1000)
                                        {
                                            if (safe->rowItemChosen)
                                                safe->rowItemChosen (result, index);
                                            return;
                                        }
                                        if (result == 1)
                                            safe->proc.setFavourite (index, ! safe->proc.isFavourite (index));
                                        else
                                            safe->proc.setPresetType (index, result - 100);
                                        safe->rebuild();
                                    });
                return;
            }
            if (e.x < starWidth)
            {
                proc.setFavourite (index, ! proc.isFavourite (index));
                rebuild();
                return;
            }
            // Selecting a row plays it, but the preset that was current when the browser opened is selected
            // already. Clicking it brings it back as it was saved, without the knobs turned since.
            if (index == proc.getCurrentPreset() && index != auditioned)
            {
                auditioned = index;
                proc.loadPreset (index);
                loaded();
            }
        }

        void audition (int row)
        {
            if (ignoreSelection || ! juce::isPositiveAndBelow (row, (int) rows.size()) || rows[(size_t) row] == proc.getCurrentPreset())
                return;
            auditioned = rows[(size_t) row];
            proc.loadPreset (auditioned);
            loaded();
        }

        void loaded()
        {
            if (onLoaded)
                onLoaded();
        }

        void done()
        {
            if (onClose)
                juce::MessageManager::callAsync ([close = onClose] { close(); });
        }

        void cancel()
        {
            proc.browserRestore();
            done();
        }

        void showSave (bool show)
        {
            saving = show;
            if (show)
            {
                barShowing = false;
                barAction = nullptr;
                barBack = nullptr;
            }
            updateFooter();
            if (show)
            {
                nameBox.setText (proc.getPatchName(), juce::dontSendNotification);
                const auto current = proc.getCurrentPreset();
                auto type = current >= 0 ? proc.presetType (current) : guessFromName (proc.getPatchName());
                typeBox.setSelectedId (type + 1, juce::dontSendNotification);
                nameBox.grabKeyboardFocus();
                nameBox.selectAll();
            }
        }

        // The bottom row is one of three things: the count and CANCEL / DONE, the SAVE AS row, or a bar.
        void updateFooter()
        {
            for (juce::Component* c : std::initializer_list<juce::Component*> { &saveLabel, &nameBox, &typeBox, &saveButton, &saveCancelButton })
                c->setVisible (saving && ! barShowing);
            for (juce::Component* c : std::initializer_list<juce::Component*> { &countLabel, &randomButton, &cancelButton, &doneButton })
                c->setVisible (! saving && ! barShowing);
            barLabel.setVisible (barShowing);
            barBackButton.setVisible (barShowing);
            barButton.setVisible (barShowing && barButton.getButtonText().isNotEmpty());
            barBoxA.setVisible (barShowing && barBoxA.getNumItems() > 0);
            barBoxB.setVisible (barShowing && barBoxB.getNumItems() > 0);
            for (juce::Component* c : std::initializer_list<juce::Component*> { &search, &saveAsButton, &menuButton, &closeButton, &sidebar, &table })
                c->setVisible (true);
        }

        void layoutBar()
        {
            auto row = footer;
            barBackButton.setBounds (row.removeFromRight (90));
            row.removeFromRight (8);
            if (barButton.getButtonText().isNotEmpty())
            {
                barButton.setBounds (row.removeFromRight (juce::jmax (90, 24 + barButton.getButtonText().length() * 8)));
                row.removeFromRight (8);
            }
            if (barBoxB.getNumItems() > 0)
            {
                barBoxB.setBounds (row.removeFromRight (90));
                row.removeFromRight (8);
            }
            if (barBoxA.getNumItems() > 0)
            {
                barBoxA.setBounds (row.removeFromRight (barBoxB.getNumItems() > 0 ? 70 : 250));
                row.removeFromRight (8);
            }
            barLabel.setBounds (row);
        }

        void save()
        {
            const auto result = proc.savePresetAs (nameBox.getText().trim(), typeBox.getSelectedId() - 1);
            if (result.failed())
            {
                if (onError)
                    onError (result.getErrorMessage());
                return;
            }
            showSave (false);
            rebuild();
        }

        void showMenu()
        {
            if (beforeMenu)
                beforeMenu();
            juce::PopupMenu menu;
            menu.addItem (1, "Save as...");
            menu.addItem (2, "Rescan the preset folder");
            menu.addItem (3, "Show the preset folder in Finder");
            if (isHidden)
                menu.addItem (4, "Show hidden presets", true, proc.getBrowseFilter().showHidden);
            if (! menuItems.empty())
                menu.addSeparator();
            for (int i = 0; i < (int) menuItems.size(); ++i)
                menu.addItem (100 + i, menuItems[(size_t) i].first);
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton),
                                [safe = juce::Component::SafePointer<Browser> (this)] (int result)
                                {
                                    if (safe == nullptr || result == 0)
                                        return;
                                    if (result == 1)       safe->showSave (true);
                                    else if (result == 2)  safe->proc.rescanPresets();
                                    else if (result == 3)  safe->proc.getPresetFolder().revealToUser();
                                    else if (result == 4)
                                    {
                                        auto f = safe->proc.getBrowseFilter();
                                        f.showHidden = ! f.showHidden;
                                        safe->setFilter (f);
                                    }
                                    else if (juce::isPositiveAndBelow (result - 100, (int) safe->menuItems.size()))
                                        safe->menuItems[(size_t) (result - 100)].second();
                                });
        }

        Proc& proc;
        Colours colours;
        FontFn font;
        juce::TextEditor search, nameBox;
        juce::ComboBox typeBox;
        juce::TextButton saveAsButton { "SAVE AS" }, menuButton { "MENU" }, closeButton { "X" }, randomButton { "RANDOM" },
                         cancelButton { "CANCEL" }, doneButton { "DONE" }, saveButton { "SAVE" }, saveCancelButton { "BACK" },
                         barButton, barBackButton { "BACK" };
        juce::ComboBox barBoxA, barBoxB;
        juce::Label countLabel, saveLabel, barLabel;
        std::function<void (int, int)> barAction;
        std::function<void()> barBack;
        bool barShowing = false;
        ListModel sideModel, tableModel;
        juce::ListBox sidebar, table;
        std::vector<SideRow> side;
        std::vector<int> rows;
        juce::Rectangle<int> titleArea, headerArea, footer;
        juce::String folderText;
        bool saving = false, ignoreSelection = false;
        int auditioned = -1;            // the last preset played from here
    };
}
