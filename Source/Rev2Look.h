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

    // The window's resize grip sits on the wooden cheek: a few faint dark score marks.
    void drawCornerResizer (juce::Graphics& g, int w, int h, bool isMouseOver, bool isMouseDragging) override
    {
        const auto s = (float) juce::jmin (w, h);
        g.setColour (juce::Colour (0xff120904).withAlpha (isMouseOver || isMouseDragging ? 0.75f : 0.4f));
        for (float i = 0.3f; i < 1.0f; i += 0.3f)
            g.drawLine ((float) w - s * i, (float) h - 1.5f, (float) w - 1.5f, (float) h - s * i, 1.2f);
    }

    // Walnut for the end cheeks: one continuous grain, drawn once at high resolution.
    static juce::Image woodImage (int width, int height, int seed)
    {
        juce::Image img (juce::Image::RGB, width, height, false);
        juce::Random rng (seed);
        const float sx = (float) width / 24.0f;                // pixels per panel unit
        float ph[8];
        for (auto& p : ph) p = rng.nextFloat() * juce::MathConstants<float>::twoPi;

        // Fine streaks: a random value per column, smoothed so neighbouring fibres differ gently.
        std::vector<float> streak ((size_t) width);
        for (auto& v : streak) v = rng.nextFloat();
        for (int pass = 0; pass < 2; ++pass)
            for (int x = 1; x + 1 < width; ++x)
                streak[(size_t) x] = 0.25f * streak[(size_t) x - 1] + 0.5f * streak[(size_t) x] + 0.25f * streak[(size_t) x + 1];

        const juce::Colour light (0xff80502f), mid (0xff58331b), dark (0xff2a140b);
        juce::Image::BitmapData px (img, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < height; ++y)
        {
            const float v = (float) y / sx;                     // panel units down the cheek
            const float warp = 3.2f * std::sin (v * 0.0045f + ph[0]) + 1.4f * std::sin (v * 0.017f + ph[1])
                             + 0.5f * std::sin (v * 0.061f + ph[2]);
            for (int x = 0; x < width; ++x)
            {
                const float u = (float) x / sx;
                // Growth rings: bands across the width that drift and wave down the length.
                const float ring = 0.5f + 0.5f * std::sin ((u + warp) * 0.95f + 0.8f * std::sin (v * 0.0023f + ph[3] + u * 0.05f));
                const float band = std::pow (ring, 4.0f);
                const float fine = streak[(size_t) x] + 0.25f * std::sin (v * 0.31f + (float) x * 1.7f + ph[4]) * 0.2f;
                float t = 0.35f + 0.45f * band + 0.35f * (fine - 0.5f);
                // Rounded edge: darker towards both long edges.
                const float e = 2.0f * std::abs (u / 24.0f - 0.5f);
                t += 0.22f * e * e * e;
                t = juce::jlimit (0.0f, 1.0f, t);
                const auto c = t < 0.5f ? light.interpolatedWith (mid, t * 2.0f) : mid.interpolatedWith (dark, (t - 0.5f) * 2.0f);
                px.setPixelColour (x, y, c);
            }
        }
        return img;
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
