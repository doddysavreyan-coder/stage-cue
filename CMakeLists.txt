cmake_minimum_required(VERSION 3.22)
project(StageCue VERSION 0.3.0)

# Taruh folder JUCE (JUCE 7 atau 8) di samping file ini: StageCue_v3/JUCE
add_subdirectory(JUCE)

juce_add_plugin(StageCue
    COMPANY_NAME "MyStudio"
    PLUGIN_MANUFACTURER_CODE Mstd
    PLUGIN_CODE Stcu
    FORMATS VST3
    PRODUCT_NAME "StageCue"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD TRUE
    VST3_CATEGORIES "Fx Tools")

target_sources(StageCue PRIVATE
    PluginProcessor.cpp
    PluginEditor.cpp)

target_compile_definitions(StageCue PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(StageCue
    PRIVATE
        juce::juce_audio_utils
        juce::juce_osc
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)
