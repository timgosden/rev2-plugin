#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Flat take on the Rev2 front panel: matte black, white legends, red LEDs.
namespace Rev2Colours
{
    const juce::Colour panel      { 0xff151515 };
    const juce::Colour section    { 0xff1a1a1a };
    const juce::Colour frame      { 0xff3c3c3c };
    const juce::Colour legend     { 0xffe8e8e8 };
    const juce::Colour dimLegend  { 0xff8a8a8a };
    const juce::Colour led        { 0xffff3b24 };
    const juce::Colour ledOff     { 0xff3a3a3a };
    const juce::Colour lcdBack    { 0xff050505 };
    const juce::Colour lcdText    { 0xfff4f4f0 };
    const juce::Colour knob       { 0xff0e0e0e };
}

class Rev2Look : public juce::LookAndFeel_V4
{
public:
    Rev2Look()
    {
        using namespace Rev2Colours;
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff1d1d1d));
        setColour (juce::PopupMenu::textColourId, legend);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, led.darker (0.3f));
        setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
        setColour (juce::ComboBox::textColourId, lcdText);
        setColour (juce::TextButton::textColourOffId, legend);
        setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    }

    static juce::Font legendFont (float size = 10.5f)
    {
        static const juce::String name = []
        {
            const auto installed = juce::Font::findAllTypefaceNames();
            for (auto* wanted : { "Helvetica Neue", "Inter", "Arial" })
                if (installed.contains (wanted))
                    return juce::String (wanted);
            return juce::Font::getDefaultSansSerifFontName();
        }();
        return juce::Font (juce::FontOptions (name, size, juce::Font::bold));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override
    {
        using namespace Rev2Colours;
        const auto size = (float) juce::jmin (w, h) - 4.0f;
        const auto c = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).getCentre();
        const auto r = size * 0.5f;

        // Scale ticks, like the printed dots around the Rev2's pots
        g.setColour (dimLegend.withAlpha (0.55f));
        for (int i = 0; i <= 10; ++i)
        {
            const auto a = startAngle + (endAngle - startAngle) * (float) i / 10.0f;
            const auto p = c.getPointOnCircumference (r + 1.0f, a);
            g.fillEllipse (p.x - 0.8f, p.y - 0.8f, 1.6f, 1.6f);
        }

        // Knob body: matte black with a soft edge
        const auto body = juce::Rectangle<float> (r * 2.0f - 6.0f, r * 2.0f - 6.0f).withCentre (c);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.fillEllipse (body.translated (0.0f, 1.5f));
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a2a2a), c.x, body.getY(),
                                                 knob, c.x, body.getBottom(), false));
        g.fillEllipse (body);
        g.setColour (knob);
        g.fillEllipse (body.reduced (2.5f));

        // Pointer
        const auto a = startAngle + pos * (endAngle - startAngle);
        juce::Path p;
        p.addRoundedRectangle (-1.2f, -body.getHeight() * 0.5f + 2.5f, 2.4f, body.getHeight() * 0.34f, 1.2f);
        g.setColour (legend);
        g.fillPath (p, juce::AffineTransform::rotation (a).translated (c));
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        using namespace Rev2Colours;
        const auto area = b.getLocalBounds().toFloat();
        const auto on = b.getToggleState();
        const auto ledRect = juce::Rectangle<float> (18.0f, 9.0f).withCentre ({ area.getCentreX(), 8.0f });

        if (on)
        {
            g.setColour (led.withAlpha (0.25f));
            g.fillRoundedRectangle (ledRect.expanded (3.0f), 4.0f);
        }
        g.setColour (on ? led : (over ? ledOff.brighter (0.2f) : ledOff));
        g.fillRoundedRectangle (ledRect, 2.0f);
        g.setColour (juce::Colours::black.withAlpha (0.6f));
        g.drawRoundedRectangle (ledRect, 2.0f, 1.0f);

        if (b.getButtonText().isNotEmpty())
        {
            g.setColour (legend);
            g.setFont (legendFont());
            g.drawFittedText (b.getButtonText(), area.withTrimmedTop (16.0f).toNearestInt(), juce::Justification::centredTop, 2);
        }
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&) override
    {
        using namespace Rev2Colours;
        const auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
        g.setColour (lcdBack);
        g.fillRoundedRectangle (r, 2.0f);
        g.setColour (frame);
        g.drawRoundedRectangle (r, 2.0f, 1.0f);
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override { return legendFont (10.0f); }

    void positionComboBoxText (juce::ComboBox& box, juce::Label& label) override
    {
        label.setBounds (box.getLocalBounds().reduced (2, 0));
        label.setFont (getComboBoxFont (box));
        label.setJustificationType (juce::Justification::centred);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        using namespace Rev2Colours;
        const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (b.getToggleState() ? led : down ? led.darker (0.4f) : (over ? juce::Colour (0xff333333) : juce::Colour (0xff262626)));
        g.fillRoundedRectangle (r, 3.0f);
        g.setColour (frame.brighter (0.2f));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override { return legendFont (10.5f); }
    juce::Font getPopupMenuFont() override { return legendFont (12.0f); }
};
