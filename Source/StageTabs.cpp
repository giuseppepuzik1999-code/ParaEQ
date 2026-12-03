#include "StageTabs.h"

StageTabs::StageTabs()
{
    addButton.setTooltip ("Weiteren EQ hinter dem letzten anhaengen (das Signal laeuft von links nach rechts durch alle EQs)");
    addButton.onClick = [this]
    {
        if (processor != nullptr)
        {
            const int k = processor->addStage();

            if (k >= 0)
                choose (k);
        }
    };
    addAndMakeVisible (addButton);

    // Umschalter Node / Range fuer den angezeigten EQ
    nodeButton.setTooltip ("Node-Modus: Baender als Punkte (Peak, Shelves)");
    rangeButton.setTooltip ("Range-Modus: das Spektrum ist in Frequenzbereiche aufgeteilt (wie bei Multiband). "
                            "Grenzen im Analyzer ziehen, Gain pro Bereich.");

    for (auto* b : { &nodeButton, &rangeButton })
    {
        b->setClickingTogglesState (false);
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3a6ea5));
        addAndMakeVisible (*b);
    }

    nodeButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    rangeButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    nodeButton.onClick  = [this] { if (processor != nullptr) { processor->setRangeMode (current, false); timerCallback(); } };
    rangeButton.onClick = [this] { if (processor != nullptr) { processor->setRangeMode (current, true);  timerCallback(); } };

    startTimerHz (10);
}

StageTabs::~StageTabs()
{
    stopTimer();
}

void StageTabs::setTarget (EQAudioProcessor& p, int stage)
{
    processor = &p;
    current = stage;
    lastCount = -1;   // erzwingt Neuzeichnen
    timerCallback();
}

void StageTabs::choose (int stage)
{
    if (onStageChosen)
        onStageChosen (stage);
}

void StageTabs::timerCallback()
{
    if (processor == nullptr)
        return;

    const int count = processor->getNumStages();
    bool changed = count != lastCount;

    for (int k = 0; k < maxEqStages; ++k)
    {
        const bool on = processor->isStageOn (k);
        const bool range = processor->isRangeMode (k);
        changed = changed || on != lastOn[(size_t) k] || range != lastRange[(size_t) k];
        lastOn[(size_t) k] = on;
        lastRange[(size_t) k] = range;
    }

    const int latency = processor->getLatencySamples();
    changed = changed || latency != lastLatency;
    lastLatency = latency;

    if (! changed)
        return;

    lastCount = count;
    resized();
    repaint();

    // Angezeigter EQ existiert nicht mehr (entfernt, Undo, Automation): letzten zeigen
    if (current >= count)
        choose (count - 1);
}

juce::Rectangle<int> StageTabs::tabBounds (int stage) const
{
    return { stage * (tabWidth + 4), 2, tabWidth, getHeight() - 2 };
}

juce::Rectangle<int> StageTabs::powerBounds (int stage) const
{
    auto t = tabBounds (stage);
    return t.removeFromLeft (24).withSizeKeepingCentre (14, 14);
}

juce::Rectangle<int> StageTabs::closeBounds (int stage) const
{
    auto t = tabBounds (stage);
    return t.removeFromRight (22).withSizeKeepingCentre (16, 16);
}

int StageTabs::tabAt (juce::Point<int> pos) const
{
    for (int k = 0; k < lastCount; ++k)
        if (tabBounds (k).contains (pos))
            return k;

    return -1;
}

void StageTabs::resized()
{
    const int count = juce::jmax (1, lastCount);
    const int x = count * (tabWidth + 4);

    addButton.setVisible (count < maxEqStages);
    addButton.setBounds (x + 2, 4, 64, getHeight() - 6);

    const bool range = processor != nullptr && processor->isRangeMode (current);
    nodeButton.setToggleState (! range, juce::dontSendNotification);
    rangeButton.setToggleState (range, juce::dontSendNotification);
    const int modeX = x + 2 + (addButton.isVisible() ? 64 + 16 : 0);
    nodeButton.setBounds (modeX, 4, 62, getHeight() - 6);
    rangeButton.setBounds (modeX + 62, 4, 62, getHeight() - 6);
}

void StageTabs::paint (juce::Graphics& g)
{
    if (processor == nullptr)
        return;

    const int count = juce::jmax (1, lastCount);

    // Grundlinie, auf der die Reiter stehen
    g.setColour (juce::Colours::white.withAlpha (0.15f));
    g.fillRect (0, getHeight() - 1, getWidth(), 1);

    for (int k = 0; k < count; ++k)
    {
        const auto t = tabBounds (k).toFloat();
        const bool selected = (k == current);
        const bool on = processor->isStageOn (k);
        const auto colour = stageColour (k);

        juce::Path tab;
        tab.addRoundedRectangle (t.getX(), t.getY(), t.getWidth(), t.getHeight() + 4.0f, 6.0f);

        g.saveState();
        g.reduceClipRegion (t.toNearestInt());
        g.setColour (selected ? juce::Colour (0xff2b3340) : juce::Colours::white.withAlpha (k == hoverTab ? 0.08f : 0.04f));
        g.fillPath (tab);
        g.setColour (colour.withAlpha (selected ? 0.95f : 0.35f));
        g.strokePath (tab, juce::PathStrokeType (selected ? 1.5f : 1.0f));
        g.restoreState();

        // Farbstreifen oben
        g.setColour (colour.withAlpha (on ? (selected ? 1.0f : 0.6f) : 0.2f));
        g.fillRoundedRectangle (t.getX() + 8.0f, t.getY() + 1.0f, t.getWidth() - 16.0f, 3.0f, 1.5f);

        // An/Aus-Punkt
        const auto pb = powerBounds (k).toFloat();
        g.setColour (on ? colour : juce::Colours::transparentBlack);
        g.fillEllipse (pb.reduced (2.0f));
        g.setColour (on ? colour : juce::Colours::white.withAlpha (0.4f));
        g.drawEllipse (pb.reduced (2.0f), 1.3f);

        // Name
        auto textArea = t.toNearestInt().withTrimmedLeft (26).withTrimmedRight (selected && count > 1 ? 22 : 6);
        g.setColour (juce::Colours::white.withAlpha (on ? (selected ? 1.0f : 0.7f) : 0.35f));
        g.setFont (juce::FontOptions (14.0f, selected ? juce::Font::bold : juce::Font::plain));
        g.drawText (stageName (k) + (on ? "" : " (aus)"), textArea, juce::Justification::centredLeft, true);

        // Kennzeichen fuer den Range-Modus
        if (processor->isRangeMode (k) && on)
        {
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.setColour (colour.withAlpha (selected ? 0.9f : 0.6f));
            g.drawText ("RANGE", textArea.withTrimmedLeft (selected ? 44 : 40), juce::Justification::centredLeft, true);
        }

        // Entfernen
        if (selected && count > 1)
        {
            const auto cb = closeBounds (k).toFloat();
            g.setColour (juce::Colours::white.withAlpha (0.5f));
            g.drawLine (cb.getX() + 4.0f, cb.getY() + 4.0f, cb.getRight() - 4.0f, cb.getBottom() - 4.0f, 1.4f);
            g.drawLine (cb.getRight() - 4.0f, cb.getY() + 4.0f, cb.getX() + 4.0f, cb.getBottom() - 4.0f, 1.4f);
        }
    }

    // Rechts: Signalweg und Latenz
    juce::String info;

    if (count > 1)
    {
        info << "Signalweg: ";

        for (int k = 0; k < count; ++k)
            info << stageName (k) << juce::String::fromUTF8 (" \xe2\x86\x92 ");

        info << "Output";
    }

    if (lastLatency > 0 && processor->getSampleRate() > 0.0)
    {
        if (info.isNotEmpty())
            info << "   ";

        info << "Latenz " << juce::roundToInt (1000.0 * lastLatency / processor->getSampleRate()) << " ms";
    }

    g.setColour (juce::Colours::white.withAlpha (0.45f));
    g.setFont (juce::FontOptions (12.0f));
    const int left = rangeButton.getRight() + 12;
    g.drawText (info, juce::Rectangle<int> (left, 0, getWidth() - left - 4, getHeight()), juce::Justification::centredRight, true);
}

void StageTabs::mouseMove (const juce::MouseEvent& e)
{
    const int t = tabAt (e.getPosition());

    if (t != hoverTab)
    {
        hoverTab = t;
        repaint();
    }

    setMouseCursor (t >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void StageTabs::mouseExit (const juce::MouseEvent&)
{
    hoverTab = -1;
    repaint();
}

void StageTabs::mouseDown (const juce::MouseEvent& e)
{
    const int k = tabAt (e.getPosition());

    if (k < 0 || processor == nullptr)
        return;

    if (e.mods.isPopupMenu())
    {
        showMenu (k);
        return;
    }

    if (powerBounds (k).expanded (4).contains (e.getPosition()))
    {
        processor->setStageOn (k, ! processor->isStageOn (k));
        timerCallback();
        return;
    }

    if (k == current && lastCount > 1 && closeBounds (k).expanded (2).contains (e.getPosition()))
    {
        processor->removeStage (k);
        choose (juce::jmin (k, processor->getNumStages() - 1));
        return;
    }

    if (k != current)
        choose (k);
}

void StageTabs::showMenu (int k)
{
    auto* p = processor;
    const int count = p->getNumStages();
    juce::Component::SafePointer<StageTabs> safeThis (this);

    auto act = [safeThis, p] (std::function<int()> action)
    {
        return [safeThis, p, action]
        {
            if (safeThis == nullptr || safeThis->processor != p)
                return;

            const int target = action();

            if (target >= 0)
                safeThis->choose (target);
            else
                safeThis->timerCallback();
        };
    };

    juce::PopupMenu menu;
    menu.addSectionHeader (stageName (k));
    menu.addItem (p->isStageOn (k) ? "Ausschalten (Bypass)" : "Einschalten", act ([p, k] { p->setStageOn (k, ! p->isStageOn (k)); return -1; }));
    menu.addItem ("Range-Modus (Frequenzbereiche)", true, p->isRangeMode (k), act ([p, k] { p->setRangeMode (k, ! p->isRangeMode (k)); return k; }));
    menu.addItem ("Duplizieren", count < maxEqStages, false, act ([p, k] { return p->duplicateStage (k); }));
    menu.addSeparator();
    menu.addItem (juce::String::fromUTF8 ("\xe2\x86\x90 Nach vorne schieben"), k > 0, false, act ([p, k] { return p->moveStage (k, -1); }));
    menu.addItem (juce::String::fromUTF8 ("Nach hinten schieben \xe2\x86\x92"), k < count - 1, false, act ([p, k] { return p->moveStage (k, +1); }));
    menu.addSeparator();
    menu.addItem ("Entfernen", count > 1, false, act ([p, k]
    {
        p->removeStage (k);
        return juce::jmin (k, p->getNumStages() - 1);
    }));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (tabBounds (k))));
}
