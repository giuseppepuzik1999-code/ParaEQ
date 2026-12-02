#include "InstanceBar.h"

namespace
{
    const juce::Colour foreignColour { 0xffffa94d };   // Orange: "du bearbeitest eine andere Instanz"
}

InstanceBar::InstanceBar (EQAudioProcessor& ownProcessor)
    : own (ownProcessor), viewed (&ownProcessor)
{
    menuButton.setTooltip ("Alle ParaEQ-Instanzen im Projekt anzeigen und bearbeiten");
    menuButton.onClick = [this] { showMenu(); };
    addAndMakeVisible (menuButton);

    overviewButton.setTooltip ("Alle Instanzen untereinander anzeigen: sortieren, ausblenden, Spektren vergleichen");
    overviewButton.setClickingTogglesState (true);
    overviewButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3a6ea5));
    overviewButton.onClick = [this]
    {
        if (onOverviewToggled)
            onOverviewToggled (overviewButton.getToggleState());
    };
    addAndMakeVisible (overviewButton);

    // Doppelklick auf den Namen = umbenennen (leer lassen = wieder automatischer Name)
    nameLabel.setEditable (false, true, false);
    nameLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    nameLabel.setTooltip ("Doppelklick zum Umbenennen");
    nameLabel.onTextChange = [this]
    {
        if (viewed != nullptr)
            InstanceRegistry::get().setCustomName (*viewed, nameLabel.getText());

        refresh();
    };
    addAndMakeVisible (nameLabel);

    backButton.onClick = [this]
    {
        if (onInstanceChosen)
            onInstanceChosen (own);
    };
    addChildComponent (backButton);

    InstanceRegistry::get().addChangeListener (this);
    refresh();
}

InstanceBar::~InstanceBar()
{
    InstanceRegistry::get().removeChangeListener (this);
}

void InstanceBar::setViewedInstance (EQAudioProcessor& p)
{
    viewed = &p;
    refresh();
}

void InstanceBar::setOverviewShown (bool shown)
{
    overviewButton.setToggleState (shown, juce::dontSendNotification);
}

void InstanceBar::changeListenerCallback (juce::ChangeBroadcaster*)
{
    refresh();
}

void InstanceBar::refresh()
{
    auto& registry = InstanceRegistry::get();

    if (! nameLabel.isBeingEdited() && viewed != nullptr)
        nameLabel.setText (registry.getDisplayName (*viewed), juce::dontSendNotification);

    nameLabel.setColour (juce::Label::textColourId, isForeign() ? foreignColour : juce::Colours::white);

    backButton.setButtonText (juce::String::fromUTF8 ("\xe2\x86\x90 Zur\xc3\xbc" "ck zu ") + registry.getDisplayName (own));
    backButton.setVisible (isForeign());
    repaint();
}

void InstanceBar::paint (juce::Graphics& g)
{
    if (isForeign())
    {
        g.setColour (foreignColour.withAlpha (0.12f));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
        g.setColour (foreignColour.withAlpha (0.7f));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 5.0f, 1.0f);
    }

    // Spurfarbe aus der DAW als kleiner Punkt vor dem Namen (falls bekannt)
    if (viewed != nullptr)
    {
        if (const auto colour = InstanceRegistry::get().getTrackColour (*viewed))
        {
            const auto l = nameLabel.getBounds().toFloat();
            g.setColour (*colour);
            g.fillEllipse (l.getX() - 12.0f, l.getCentreY() - 4.0f, 8.0f, 8.0f);
        }
    }

    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.setFont (juce::FontOptions (12.0f));
    g.drawText (isForeign() ? "Bearbeitet:" : "Instanz:",
                juce::Rectangle<int> (menuButton.getRight() + 8, 0, 70, getHeight()),
                juce::Justification::centredLeft);
}

void InstanceBar::resized()
{
    auto area = getLocalBounds().reduced (3);

    menuButton.setBounds (area.removeFromLeft (110));
    backButton.setBounds (area.removeFromRight (240));
    area.removeFromRight (8);
    overviewButton.setBounds (area.removeFromRight (100));
    area.removeFromLeft (82);   // "Instanz:" + Farbpunkt
    nameLabel.setBounds (area.removeFromLeft (280));
}

void InstanceBar::showMenu()
{
    auto& registry = InstanceRegistry::get();
    const auto instances = registry.getInstances();
    juce::Component::SafePointer<InstanceBar> safeThis (this);

    // Fuehrt eine Aktion nur aus, wenn Fenster und Instanz bei der Auswahl noch existieren
    auto withInstance = [safeThis] (EQAudioProcessor* p, std::function<void (InstanceBar&, EQAudioProcessor&)> action)
    {
        return [safeThis, p, action]
        {
            if (safeThis != nullptr && InstanceRegistry::get().contains (p))
                action (*safeThis, *p);
        };
    };

    juce::PopupMenu menu;
    menu.addSectionHeader ("ParaEQ im Projekt (" + juce::String ((int) instances.size()) + ")");

    juce::PopupMenu hiddenMenu;

    for (auto* p : instances)
    {
        if (registry.isHidden (*p) && p != viewed)
        {
            // Ausgeblendete Instanzen: Klick blendet wieder ein
            hiddenMenu.addItem (registry.getDisplayName (*p) + " einblenden",
                                withInstance (p, [] (InstanceBar&, EQAudioProcessor& target)
                                {
                                    InstanceRegistry::get().setHidden (target, false);
                                }));
            continue;
        }

        juce::String text = registry.getDisplayName (*p);

        if (p == &own)
            text << "   (dieses Fenster)";

        juce::PopupMenu::Item item (text);
        item.setTicked (p == viewed);

        if (const auto colour = registry.getTrackColour (*p))
            item.setColour (colour->withMultipliedBrightness (1.4f));

        item.setAction (withInstance (p, [] (InstanceBar& bar, EQAudioProcessor& target)
        {
            if (bar.onInstanceChosen)
                bar.onInstanceChosen (target);
        }));

        menu.addItem (item);
    }

    if (hiddenMenu.getNumItems() > 0)
        menu.addSubMenu ("Ausgeblendet (" + juce::String (hiddenMenu.getNumItems()) + ")", hiddenMenu);

    menu.addSeparator();

    menu.addItem (juce::String::fromUTF8 ("Alle vergleichen (sortieren, ausblenden)â¦"), [safeThis]
    {
        if (safeThis != nullptr && safeThis->onOverviewToggled)
        {
            safeThis->setOverviewShown (true);
            safeThis->onOverviewToggled (true);
        }
    });

    if (viewed != nullptr)
    {
        const bool viewedHidden = registry.isHidden (*viewed);
        menu.addItem (viewedHidden ? "Diese Instanz wieder einblenden" : "Diese Instanz ausblenden",
                      withInstance (viewed, [viewedHidden] (InstanceBar&, EQAudioProcessor& target)
                      {
                          InstanceRegistry::get().setHidden (target, ! viewedHidden);
                      }));
    }

    menu.addItem (juce::String::fromUTF8 ("Umbenennen\xe2\x80\xa6"), [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->nameLabel.showEditor();
    });

    if (viewed != nullptr && registry.getCustomName (*viewed).isNotEmpty())
        menu.addItem (juce::String::fromUTF8 ("Automatischen Namen verwenden"),
                      withInstance (viewed, [] (InstanceBar&, EQAudioProcessor& target)
                      {
                          InstanceRegistry::get().setCustomName (target, {});
                      }));

    // Einstellungen einer anderen Instanz in die angezeigte uebernehmen
    juce::PopupMenu copyMenu;

    for (auto* source : instances)
    {
        if (source == viewed)
            continue;

        copyMenu.addItem (registry.getDisplayName (*source), withInstance (source, [] (InstanceBar& bar, EQAudioProcessor& src)
        {
            if (bar.viewed != nullptr && InstanceRegistry::get().contains (bar.viewed))
                bar.viewed->apvts.replaceState (src.apvts.copyState());
        }));
    }

    menu.addSubMenu (juce::String::fromUTF8 ("Einstellungen \xc3\xbc" "bernehmen von"), copyMenu, copyMenu.getNumItems() > 0);

    if (isForeign())
    {
        menu.addSeparator();
        menu.addItem (backButton.getButtonText(), [safeThis]
        {
            if (safeThis != nullptr && safeThis->onInstanceChosen)
                safeThis->onInstanceChosen (safeThis->own);
        });
    }

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuButton));
}
