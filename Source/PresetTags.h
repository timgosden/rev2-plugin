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

    // From the name alone. "AML Divine BA Rolling" and "Warm Pad" both work; the first word
    // that says something wins, so "Bass Pluck" is a bass. Short codes count when written in
    // capitals or as the first or second word, so "Back to the Future" doesn't become a bass.
    inline int guessFromName (const juce::String& name)
    {
        juce::StringArray tokens;
        tokens.addTokens (name, " _-.:/()[]+,", "");
        tokens.removeEmptyStrings();
        for (int i = 0; i < tokens.size(); ++i)
        {
            const auto w = tokens[i].toUpperCase();
            if (w.length() <= 3 && i > 1 && tokens[i] != w)
                continue;
            if (const auto t = typeForWord (w); t != untyped)
                return t;
        }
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

    //==========================================================================
    // Row of type buttons: ALL, a star for favourites, then each type with its count.
    class TypeBar : public juce::Component
    {
    public:
        struct Colours { juce::Colour text, dim, on, frame, back; };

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
                g.setColour (on ? juce::Colours::white : (empty ? colours.dim.withAlpha (0.5f) : colours.text));
                g.setFont (font (10.5f));
                g.drawText (labelFor (i), r.toNearestInt().withTrimmedBottom (r.getHeight() > 30 ? 12 : 0), juce::Justification::centred);
                if (r.getHeight() > 30)
                {
                    g.setColour (on ? juce::Colours::white.withAlpha (0.75f) : colours.dim);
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
}
