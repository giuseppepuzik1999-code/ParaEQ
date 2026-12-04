#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// Aussehen der ganzen Oberflaeche (seit v0.14.0):
// schwarzer Hintergrund, etwas hellere graue Felder fuer die Bedienelemente, klare eckige Kanten,
// leuchtende Kaestchen statt Haekchen, Auswahlfelder mit "<  >" (Mausrad schaltet um) und
// schattierte Drehregler mit farbigem Ring, der die Stellung zeigt.
namespace Theme
{
    inline const juce::Colour background   { 0xff000000 };   // Fensterhintergrund
    inline const juce::Colour panel        { 0xff1c1e22 };   // Felder mit Bedienelementen
    inline const juce::Colour panelBorder  { 0xff2b2e34 };
    inline const juce::Colour control      { 0xff0c0d10 };   // Knoepfe, Auswahlfelder
    inline const juce::Colour controlBorder{ 0xff33373e };
    inline const juce::Colour plot         { 0xff060708 };   // Analyzer-Flaeche
    inline const juce::Colour text         { 0xffe6eaef };
    inline const juce::Colour textDim      { 0xff8a94a0 };
    inline const juce::Colour accent       { 0xff4fb3ff };   // allgemeine Hervorhebung (blau)
    inline const juce::Colour accentFill   { 0xff2a5d8a };
    inline const juce::Colour dynamics     { 0xffffb347 };   // Akzentfarbe der Dynamik
    inline const juce::Colour filter       { 0xff4fd69c };   // Akzentfarbe Filter (wenn keine Bandfarbe)

    // Felder mit farbiger Oberkante (Filter / Dynamik / LFO)
    void drawPanel (juce::Graphics&, juce::Rectangle<int> area, juce::Colour accent, const juce::String& title);

    // Leuchtendes Kaestchen (an/aus)
    void drawLed (juce::Graphics&, juce::Rectangle<float> box, juce::Colour colour, bool on);

    // Geometrie der Drehregler, damit die LFO-Ringe (ModRingOverlay) genau aussen herum liegen
    struct KnobGeometry
    {
        juce::Point<float> centre;
        float arcRadius = 0.0f;   // Mitte des farbigen Rings
        float arcWidth = 0.0f;
        float capRadius = 0.0f;   // Knopf in der Mitte
        float modRadius = 0.0f;   // LFO-Ring
    };

    KnobGeometry knobGeometry (juce::Rectangle<float> sliderBounds);
}

class ParaLookAndFeel : public juce::LookAndFeel_V4
{
public:
    ParaLookAndFeel();

    // Fuer Regler mit Nullpunkt in der Mitte (Gain, Range, Output): Eigenschaft "bipolar" = true
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                           float rotaryStartAngle, float rotaryEndAngle, juce::Slider&) override;

    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                           float minSliderPos, float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;

    juce::Label* createSliderTextBox (juce::Slider&) override;

    // Schaltflaechen mit der Eigenschaft "led" = true zeigen links ein leuchtendes Kaestchen
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                               bool isMouseOverButton, bool isButtonDown) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool isMouseOverButton, bool isButtonDown) override;

    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool isMouseOverButton, bool isButtonDown) override;

    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;

    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    void drawTooltip (juce::Graphics&, const juce::String& text, int width, int height) override;
    void drawCornerResizer (juce::Graphics&, int w, int h, bool isMouseOver, bool isMouseDragging) override;
};

// Auswahlfeld, bei dem das Mausrad den Eintrag wechselt (Klick oeffnet weiterhin die Liste)
inline void enableWheelSelection (juce::ComboBox& box)
{
    box.setScrollWheelEnabled (true);
    box.setTooltip (box.getTooltip().isEmpty() ? juce::String ("Mausrad = umschalten, Klick = Liste")
                                               : box.getTooltip() + " (Mausrad = umschalten)");
}
