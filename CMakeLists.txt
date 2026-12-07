cmake_minimum_required(VERSION 3.22)

project(ParaEQ VERSION 0.16.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE wird beim ersten Konfigurieren automatisch von GitHub geholt
include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW ON
)
FetchContent_MakeAvailable(JUCE)

# Schalter (Standardwerte passen fuers Bauen zu Hause, die CI-Pipeline setzt sie anders)
option(PARAEQ_COPY_PLUGIN "Plugin nach dem Bauen in den System-Plugin-Ordner kopieren" ON)
option(PARAEQ_BUILD_TESTS "Automatische Tests mitbauen (ParaEQTests, laeuft mit ctest)" OFF)

# Auf dem Mac zusaetzlich Audio Unit (fuer Logic, GarageBand)
set(PARAEQ_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND PARAEQ_FORMATS AU)
endif()

juce_add_plugin(ParaEQ
    COMPANY_NAME "MeineFirma"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    PLUGIN_MANUFACTURER_CODE Mfrm
    PLUGIN_CODE Eq06    # bewusst unveraendert: bestehende Projekte laden die neue Version
    FORMATS ${PARAEQ_FORMATS}
    COPY_PLUGIN_AFTER_BUILD ${PARAEQ_COPY_PLUGIN}    # Windows: nach C:\Program Files\Common Files\VST3 (Admin-Rechte noetig)
    PRODUCT_NAME "EQT")    # angezeigter Name (frueher "ParaEQ"); Ziel heisst intern weiter ParaEQ

target_sources(ParaEQ PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h
    Source/AnalyzerComponent.cpp
    Source/AnalyzerComponent.h
    Source/SpectralDynamics.cpp
    Source/SpectralDynamics.h
    Source/FilterDesign.cpp
    Source/FilterDesign.h

    Source/InstanceRegistry.cpp
    Source/InstanceRegistry.h
    Source/InstanceBar.cpp
    Source/InstanceBar.h
    Source/InstanceOverview.cpp
    Source/InstanceOverview.h
    Source/SpectrumTap.h
    Source/SidechainBus.h
    Source/StageTabs.cpp
    Source/StageTabs.h
    Source/LfoPanel.cpp
    Source/ParaLookAndFeel.cpp
    Source/ParaLookAndFeel.h
    Source/LfoPanel.h
    Source/MacroPanel.cpp
    Source/MacroPanel.h)

target_compile_definitions(ParaEQ PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(ParaEQ
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(PARAEQ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
