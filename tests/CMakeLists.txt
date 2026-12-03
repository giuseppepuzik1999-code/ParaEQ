# Automatische Tests fuer ParaEQ.
# Das Testprogramm benutzt denselben Plugin-Code wie die VST3 (die "Shared Code"-Bibliothek
# ParaEQ, die juce_add_plugin anlegt) und prueft ihn ohne DAW.

add_executable(ParaEQTests ParaEQTests.cpp)

# Gleiche Include-Pfade und Defines wie der Plugin-Code, damit die JUCE-Header passen
target_include_directories(ParaEQTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Source
    $<TARGET_PROPERTY:ParaEQ,INCLUDE_DIRECTORIES>)
target_compile_definitions(ParaEQTests PRIVATE
    $<TARGET_PROPERTY:ParaEQ,COMPILE_DEFINITIONS>)

target_link_libraries(ParaEQTests PRIVATE
    ParaEQ
    juce::juce_recommended_config_flags)

add_test(NAME ParaEQTests COMMAND ParaEQTests)

