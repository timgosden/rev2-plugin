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
            types.clear();
            favourites.clear();
            if (! file.existsAsFile())
                return;
            const auto json = juce::JSON::parse (file);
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
                    }
                }
        }

        // -1 if Tim hasn't set one
        int typeFor (const juce::String& key) const
        {
            const auto it = types.find (key);
            return it != types.end() ? it->second : -1;
        }
        bool isFavourite (const juce::String& key) const { return favourites.count (key) > 0; }

        void setType (const juce::String& key, int type) { if (type < 0) types.erase (key); else types[key] = type; save(); }
        void setFavourite (const juce::String& key, bool on) { if (on) favourites.insert (key); else favourites.erase (key); save(); }

    private:
        void save()
        {
            if (file == juce::File())
                return;
            auto* root = new juce::DynamicObject();
            std::set<juce::String> keys (favourites);
            for (auto& [k, t] : types)
                keys.insert (k);
            for (auto& k : keys)
            {
                auto* entry = new juce::DynamicObject();
                if (const auto t = typeFor (k); t >= 0)
                    entry->setProperty ("type", juce::String (typeName (t)));
                if (isFavourite (k))
                    entry->setProperty ("fav", true);
                root->setProperty (k, juce::var (entry));
            }
            file.replaceWithText (juce::JSON::toString (juce::var (root)));
        }

        juce::File file;
        std::map<juce::String, int> types;
        std::set<juce::String> favourites;
    };

    //==========================================================================
    // What the browser is showing. Kept by the processor so it survives closing the
    // browser, and so the panel's < > buttons step through the same list.
    struct Filter
    {
        juce::String search, bank;      // bank: empty = all banks
        int type = -1;                  // -1 = all types
        bool favouritesOnly = false;
    };

    struct Colours { juce::Colour text, dim, on, frame, back, onText = juce::Colours::white; };
    using FontFn = std::function<juce::Font (float)>;

    //==========================================================================
    // Filtering, shared by every plugin. Presets need .name and .bank.
    template <typename Presets, typename TypeOf, typename FavOf>
    std::vector<int> filter (const Presets& presets, const Filter& f, TypeOf typeOf, FavOf isFav)
    {
        std::vector<int> rows;
        juce::StringArray words;
        words.addTokens (f.search.trim(), " ", "\"");
        words.removeEmptyStrings();
        for (int i = 0; i < (int) presets.size(); ++i)
        {
            const auto& p = presets[(size_t) i];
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
        return rows;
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
    // Row of type buttons: ALL, a star for favourites, then each type with its count.
    class TypeBar : public juce::Component
    {
    public:
        TypeBar (Colours c, std::function<juce::Font (float)> fontFn) : colours (c), font (std::move (fontFn)) {}

        std::function<void()> onChange;
        int type = -1;
        bool favouritesOnly = false;
        std::array<int, numTypes> counts {};
        int favouriteCount = 0, total = 0;

        void paint (juce::Graphics& g) override
        {
            for (int i = 0; i < numChips; ++i)
            {
                const auto r = chipBounds (i).toFloat().reduced (1.5f, 1.0f);
                const bool on = isOn (i);
                const bool empty = countFor (i) == 0 && ! on;
                g.setColour (on ? colours.on : colours.back);
                g.fillRoundedRectangle (r, 4.0f);
                g.setColour (on ? colours.on.brighter (0.3f) : colours.frame);
                g.drawRoundedRectangle (r, 4.0f, 1.0f);
                g.setColour (on ? colours.onText : (empty ? colours.dim.withAlpha (0.5f) : colours.text));
                g.setFont (font (10.5f));
                g.drawText (labelFor (i), r.toNearestInt().withTrimmedBottom (r.getHeight() > 30 ? 12 : 0), juce::Justification::centred);
                if (r.getHeight() > 30)
                {
                    g.setColour (on ? colours.onText.withAlpha (0.75f) : colours.dim);
                    g.setFont (font (9.0f));
                    g.drawText (juce::String (countFor (i)), r.toNearestInt().withTrimmedTop ((int) r.getHeight() - 16), juce::Justification::centred);
                }
            }
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            for (int i = 0; i < numChips; ++i)
                if (chipBounds (i).contains (e.getPosition()))
                {
                    if (i == 1)
                        favouritesOnly = ! favouritesOnly;
                    else if (i == 0)
                    {
                        type = -1;
                        favouritesOnly = false;
                    }
                    else
                        type = (type == chipType (i)) ? -1 : chipType (i);
                    repaint();
                    if (onChange)
                        onChange();
                    return;
                }
        }

    private:
        // ALL, FAV, then PAD .. FX, then OTHER last
        static constexpr int numChips = 2 + numTypes;
        static int chipType (int i) { return i - 2 + 1 < numTypes ? i - 2 + 1 : untyped; }

        juce::Rectangle<int> chipBounds (int i) const
        {
            const auto w = (float) getWidth() / (float) numChips;
            return { juce::roundToInt (w * (float) i), 0, juce::roundToInt (w * (float) (i + 1)) - juce::roundToInt (w * (float) i), getHeight() };
        }
        bool isOn (int i) const { return i == 0 ? (type < 0 && ! favouritesOnly) : i == 1 ? favouritesOnly : type == chipType (i); }
        int countFor (int i) const { return i == 0 ? total : i == 1 ? favouriteCount : counts[(size_t) chipType (i)]; }
        juce::String labelFor (int i) const { return i == 0 ? "ALL" : i == 1 ? juce::String (juce::CharPointer_UTF8 ("\xe2\x98\x85 FAV")) : typeName (chipType (i)); }

        Colours colours;
        std::function<juce::Font (float)> font;
    };

    //==========================================================================
    // The browser's list and filters: search, bank menu, RANDOM, type buttons, a count
    // and the list itself. Each plugin puts its own buttons (folder, save, get from synth)
    // above it. Proc needs the preset calls that Rev2 Link's processor has.
    template <typename Proc>
    class Browser : public juce::Component,
                    private juce::ListBoxModel
    {
    public:
        Browser (Proc& p, Colours c, FontFn fontFn)
            : proc (p), colours (c), font (fontFn), typeBar (c, fontFn)
        {
            search.setTextToShowWhenEmpty ("Search names, banks or types", colours.dim);
            search.setFont (font (12.0f));
            search.setColour (juce::TextEditor::backgroundColourId, colours.back);
            search.setColour (juce::TextEditor::textColourId, colours.text);
            search.setColour (juce::TextEditor::outlineColourId, colours.frame);
            search.setColour (juce::TextEditor::focusedOutlineColourId, colours.text.withAlpha (0.5f));
            search.setText (proc.getBrowseFilter().search, juce::dontSendNotification);
            search.onTextChange = [this] { updateFilter(); };
            search.onReturnKey = [this] { list.grabKeyboardFocus(); };

            bankBox.setColour (juce::ComboBox::backgroundColourId, colours.back);
            bankBox.setColour (juce::ComboBox::outlineColourId, colours.frame);
            bankBox.setColour (juce::ComboBox::textColourId, colours.text);
            bankBox.setColour (juce::ComboBox::arrowColourId, colours.dim);
            bankBox.onChange = [this] { updateFilter(); };

            typeBar.type = proc.getBrowseFilter().type;
            typeBar.favouritesOnly = proc.getBrowseFilter().favouritesOnly;
            typeBar.onChange = [this] { updateFilter(); };

            for (auto* l : { &folderLabel, &countLabel })
            {
                l->setFont (font (10.0f));
                l->setColour (juce::Label::textColourId, colours.dim);
            }
            countLabel.setJustificationType (juce::Justification::centredRight);

            list.setModel (this);
            list.setRowHeight (24);
            list.setColour (juce::ListBox::backgroundColourId, colours.back);
            list.setColour (juce::ListBox::outlineColourId, colours.frame);
            list.setOutlineThickness (1);

            randomButton.onClick = [this] { proc.loadRandomPreset(); if (onLoaded) onLoaded(); };

            for (juce::Component* comp : std::initializer_list<juce::Component*> { &search, &bankBox, &randomButton, &typeBar, &folderLabel, &countLabel, &list })
                addAndMakeVisible (comp);
        }

        std::function<void()> onLoaded;     // after a preset is auditioned from here
        int typeBarHeight = 38;

        void resized() override
        {
            auto r = getLocalBounds();
            auto top = r.removeFromTop (26);
            randomButton.setBounds (top.removeFromRight (90));
            top.removeFromRight (8);
            bankBox.setBounds (top.removeFromRight (juce::jmin (260, top.getWidth() / 2)));
            top.removeFromRight (8);
            search.setBounds (top);
            r.removeFromTop (8);
            typeBar.setBounds (r.removeFromTop (typeBarHeight));
            r.removeFromTop (4);
            auto info = r.removeFromTop (18);
            countLabel.setBounds (info.removeFromRight (160));
            folderLabel.setBounds (info);
            r.removeFromTop (4);
            list.setBounds (r);
        }

        void setFolderText (const juce::String& text) { folderLabel.setText (text, juce::dontSendNotification); }

        void rebuild()
        {
            refreshBanks();

            // Counts on the type buttons follow the bank and search, not the type itself.
            auto any = proc.getBrowseFilter();
            any.type = -1;
            any.favouritesOnly = false;
            const auto all = filter (proc.getPresets(), any, [this] (int i) { return proc.presetType (i); }, [this] (int i) { return proc.isFavourite (i); });
            typeBar.counts.fill (0);
            typeBar.favouriteCount = 0;
            typeBar.total = (int) all.size();
            for (auto i : all)
            {
                ++typeBar.counts[(size_t) proc.presetType (i)];
                if (proc.isFavourite (i))
                    ++typeBar.favouriteCount;
            }
            typeBar.repaint();

            rows = proc.filteredPresets();
            countLabel.setText (juce::String ((int) rows.size()) + " of " + juce::String ((int) proc.getPresets().size()) + " presets", juce::dontSendNotification);
            list.updateContent();
            const auto it = std::find (rows.begin(), rows.end(), proc.getCurrentPreset());
            if (it != rows.end())
                list.selectRow ((int) (it - rows.begin()), true, false);
            else
                list.deselectAllRows();
            list.repaint();
        }

    private:
        void updateFilter()
        {
            Filter f;
            f.search = search.getText();
            f.bank = bankFor (bankBox.getSelectedId());
            f.type = typeBar.type;
            f.favouritesOnly = typeBar.favouritesOnly;
            proc.setBrowseFilter (f);
            rebuild();
        }

        // Bank menu: all banks, the loose banks, then each subfolder with "all of it" and its banks.
        void refreshBanks()
        {
            const auto all = proc.getBanks();
            if (all == shownBanks && bankBox.getNumItems() > 0)
                return;
            shownBanks = all;
            bankIds.clear();
            bankBox.clear (juce::dontSendNotification);
            bankBox.addItem ("All banks", 1);
            bankIds.add ({});
            juce::String lastFolder;
            for (auto& b : all)
            {
                const auto folderName = b.containsChar ('/') ? b.upToLastOccurrenceOf ("/", false, false) : juce::String();
                if (folderName != lastFolder && folderName.isNotEmpty())
                {
                    bankBox.addSectionHeading (folderName);
                    bankIds.add (folderName);
                    bankBox.addItem ("All of " + folderName, bankIds.size());
                }
                lastFolder = folderName;
                bankIds.add (b);
                bankBox.addItem (b.fromLastOccurrenceOf ("/", false, false), bankIds.size());
            }
            auto f = proc.getBrowseFilter();
            const auto idx = bankIds.indexOf (f.bank);
            bankBox.setSelectedId (idx >= 0 ? idx + 1 : 1, juce::dontSendNotification);
            if (idx < 0 && f.bank.isNotEmpty())
            {
                f.bank = {};
                proc.setBrowseFilter (f);
            }
        }

        juce::String bankFor (int id) const { return juce::isPositiveAndBelow (id - 1, bankIds.size()) ? bankIds[id - 1] : juce::String(); }

        int getNumRows() override { return (int) rows.size(); }

        static constexpr int starWidth = 26;

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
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
            const auto text = selected ? colours.onText : colours.text;
            const bool fav = proc.isFavourite (index);
            g.setColour (fav ? (selected ? colours.onText : colours.on) : (selected ? colours.onText.withAlpha (0.5f) : colours.dim.withAlpha (0.45f)));
            g.setFont (juce::Font (juce::FontOptions (15.0f)));
            g.drawText (juce::String (juce::CharPointer_UTF8 (fav ? "\xe2\x98\x85" : "\xe2\x98\x86")), 0, 0, starWidth, h, juce::Justification::centred);

            g.setColour (text);
            g.setFont (font (12.0f));
            g.drawText (p.name, starWidth + 2, 0, w / 2 - starWidth, h, juce::Justification::centredLeft);

            const auto type = proc.presetType (index);
            const auto badge = juce::Rectangle<int> (w / 2 + 8, 4, 54, h - 8);
            if (type != untyped)
            {
                g.setColour (selected ? colours.onText.withAlpha (0.25f) : colours.frame);
                g.fillRoundedRectangle (badge.toFloat(), 3.0f);
                g.setColour (selected ? colours.onText : colours.text.withAlpha (0.85f));
                g.setFont (font (9.0f));
                g.drawText (typeName (type), badge, juce::Justification::centred);
            }
            g.setColour (selected ? colours.onText.withAlpha (0.75f) : colours.dim);
            g.setFont (font (10.0f));
            g.drawText (p.source, badge.getRight() + 8, 0, w - badge.getRight() - 18, h, juce::Justification::centredRight);
        }

        void listBoxItemClicked (int row, const juce::MouseEvent& e) override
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
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&list).withMousePosition(),
                                    [safe = juce::Component::SafePointer<Browser> (this), index] (int result)
                                    {
                                        if (safe == nullptr || result == 0)
                                            return;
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
            }
        }

        void selectedRowsChanged (int row) override
        {
            if (juce::isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row] != proc.getCurrentPreset())
            {
                proc.loadPreset (rows[(size_t) row]);
                if (onLoaded)
                    onLoaded();
            }
        }

        Proc& proc;
        Colours colours;
        FontFn font;
        juce::TextEditor search;
        juce::ComboBox bankBox;
        juce::TextButton randomButton { "RANDOM" };
        TypeBar typeBar;
        juce::Label folderLabel, countLabel;
        juce::ListBox list;
        std::vector<int> rows;
        juce::StringArray shownBanks, bankIds;
    };
}
