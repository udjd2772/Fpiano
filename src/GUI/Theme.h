#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace sfim {
namespace theme {
inline const juce::Colour background{0xff0f1115}, surface{0xff171a20}, raised{0xff20242c}, line{0xff2d323d},
    text{0xffe9e6df}, muted{0xff8f949e}, accent{0xffcaa760}, ok{0xff74c095}, warning{0xffe2a75a}, error{0xffe57373};

inline juce::Font font(float height, bool bold = false) {
    return juce::Font(juce::FontOptions(height, bold ? juce::Font::bold : juce::Font::plain));
}
inline juce::Font mono(float height) {
    return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), height, juce::Font::plain));
}
/** Rounded panel with an optional small-caps title in its top-left corner. */
inline void card(juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title = {}) {
    const auto r = area.toFloat().reduced(0.5f);
    g.setColour(surface);
    g.fillRoundedRectangle(r, 8.0f);
    g.setColour(line);
    g.drawRoundedRectangle(r, 8.0f, 1.0f);
    if (title.isNotEmpty()) {
        g.setColour(accent);
        g.setFont(font(11.5f, true));
        g.drawText(title, area.reduced(12, 6).removeFromTop(16), juce::Justification::centredLeft);
    }
}
} // namespace theme

/** Graphite and champagne look shared by every tab. */
class SfimLook : public juce::LookAndFeel_V4 {
public:
    SfimLook() {
        using namespace theme;
        setColourScheme({background, raised, surface, line, text, raised, text, accent.withAlpha(0.3f), text});
        const auto set = [this](int id, juce::Colour c) { setColour(id, c); };
        set(juce::ResizableWindow::backgroundColourId, background);
        set(juce::TextButton::buttonColourId, raised);
        set(juce::TextButton::buttonOnColourId, accent);
        set(juce::TextButton::textColourOffId, text);
        set(juce::TextButton::textColourOnId, background);
        set(juce::ToggleButton::tickColourId, accent);
        set(juce::ToggleButton::textColourId, text);
        set(juce::ComboBox::backgroundColourId, raised);
        set(juce::ComboBox::outlineColourId, line);
        set(juce::ComboBox::arrowColourId, accent);
        set(juce::PopupMenu::backgroundColourId, raised);
        set(juce::PopupMenu::highlightedBackgroundColourId, accent);
        set(juce::PopupMenu::highlightedTextColourId, background);
        set(juce::TextEditor::backgroundColourId, background);
        set(juce::TextEditor::outlineColourId, line);
        set(juce::TextEditor::focusedOutlineColourId, accent);
        set(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
        set(juce::Label::textColourId, text);
        set(juce::ListBox::backgroundColourId, background);
        set(juce::ListBox::outlineColourId, line);
        set(juce::TableHeaderComponent::backgroundColourId, raised);
        set(juce::TableHeaderComponent::textColourId, muted);
        set(juce::Slider::textBoxTextColourId, text);
        set(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        set(juce::ScrollBar::thumbColourId, line.brighter(0.4f));
        set(juce::ProgressBar::backgroundColourId, background);
        set(juce::ProgressBar::foregroundColourId, accent);
    }

    juce::Font getTextButtonFont(juce::TextButton&, int height) override {
        return theme::font(juce::jmin(14.0f, float(height) * 0.55f));
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override {
        const auto r = b.getLocalBounds().toFloat().reduced(0.5f);
        const bool primary = b.getProperties()["primary"] || b.getToggleState();
        auto fill = primary ? theme::accent : theme::raised;
        if (down) fill = fill.darker(0.2f);
        else if (over) fill = fill.brighter(0.08f);
        if (!b.isEnabled()) fill = theme::raised.withAlpha(0.5f);
        g.setColour(fill);
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(primary && b.isEnabled() ? theme::accent.brighter(0.2f) : theme::line);
        g.drawRoundedRectangle(r, 6.0f, 1.0f);
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) override {
        const bool primary = b.getProperties()["primary"] || b.getToggleState();
        g.setFont(getTextButtonFont(b, b.getHeight()));
        g.setColour(!b.isEnabled() ? theme::muted.withAlpha(0.6f) : primary ? theme::background : theme::text);
        g.drawFittedText(b.getButtonText(), b.getLocalBounds().reduced(4, 0), juce::Justification::centred, 1);
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float position, float start, float end,
                          juce::Slider& slider) override {
        const auto area = juce::Rectangle<int>(x, y, w, h).toFloat().reduced(4.0f);
        const float radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f;
        if (radius < 8.0f) return;
        const auto centre = area.getCentre();
        const float angle = start + position * (end - start);
        juce::Path track, value;
        track.addCentredArc(centre.x, centre.y, radius - 2.0f, radius - 2.0f, 0.0f, start, end, true);
        value.addCentredArc(centre.x, centre.y, radius - 2.0f, radius - 2.0f, 0.0f, start, angle, true);
        const juce::PathStrokeType stroke(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour(theme::line);
        g.strokePath(track, stroke);
        g.setColour(slider.isEnabled() ? theme::accent : theme::muted);
        g.strokePath(value, stroke);
        const float inner = radius - 8.0f;
        g.setGradientFill({theme::raised.brighter(0.12f), centre.x, centre.y - inner, theme::surface, centre.x, centre.y + inner, false});
        g.fillEllipse(centre.x - inner, centre.y - inner, inner * 2, inner * 2);
        juce::Path pointer;
        pointer.addRoundedRectangle(-1.25f, -inner + 2.0f, 2.5f, inner * 0.45f, 1.0f);
        g.setColour(theme::text);
        g.fillPath(pointer, juce::AffineTransform::rotation(angle).translated(centre.x, centre.y));
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float position, float, float,
                          juce::Slider::SliderStyle style, juce::Slider& slider) override {
        if (style != juce::Slider::LinearHorizontal) {
            LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, position, 0, 0, style, slider);
            return;
        }
        const float cy = float(y) + float(h) * 0.5f;
        g.setColour(theme::line);
        g.fillRoundedRectangle(float(x), cy - 2.0f, float(w), 4.0f, 2.0f);
        g.setColour(theme::accent);
        g.fillRoundedRectangle(float(x), cy - 2.0f, juce::jmax(0.0f, position - float(x)), 4.0f, 2.0f);
        g.setColour(theme::text);
        g.fillEllipse(position - 5.0f, cy - 5.0f, 10.0f, 10.0f);
    }

    int getTabButtonBestWidth(juce::TabBarButton& b, int) override {
        return juce::GlyphArrangement::getStringWidthInt(theme::font(14.0f, true), b.getButtonText()) + 40;
    }
    void drawTabButton(juce::TabBarButton& b, juce::Graphics& g, bool over, bool) override {
        const auto area = b.getLocalBounds();
        const bool front = b.isFrontTab();
        g.setColour(front ? theme::surface : theme::background);
        g.fillRect(area);
        g.setColour(front ? theme::text : over ? theme::text.withAlpha(0.8f) : theme::muted);
        g.setFont(theme::font(14.0f, front));
        g.drawText(b.getButtonText(), area, juce::Justification::centred);
        if (front) {
            g.setColour(theme::accent);
            g.fillRect(area.withTop(area.getBottom() - 2).reduced(14, 0));
        }
    }
    void drawTabAreaBehindFrontButton(juce::TabbedButtonBar& bar, juce::Graphics& g, int w, int h) override {
        juce::ignoreUnused(bar);
        g.setColour(theme::line);
        g.fillRect(0, h - 1, w, 1);
    }

    void drawProgressBar(juce::Graphics& g, juce::ProgressBar&, int w, int h, double progress, const juce::String&) override {
        const auto r = juce::Rectangle<float>(0, 0, float(w), float(h));
        g.setColour(theme::background);
        g.fillRoundedRectangle(r, float(h) * 0.5f);
        g.setColour(theme::accent);
        if (progress >= 0.0 && progress <= 1.0) {
            if (progress > 0.0) g.fillRoundedRectangle(r.withWidth(juce::jmax(float(h), float(w) * float(progress))), float(h) * 0.5f);
        } else { // indeterminate: a block that keeps moving
            const float phase = float(juce::Time::getMillisecondCounter() % 1600) / 1600.0f;
            const float block = float(w) * 0.25f;
            g.fillRoundedRectangle(r.withX(phase * (float(w) - block)).withWidth(block), float(h) * 0.5f);
        }
    }
};

} // namespace sfim
