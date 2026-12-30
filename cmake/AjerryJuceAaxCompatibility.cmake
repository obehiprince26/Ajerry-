# Applies the narrowly-scoped JUCE 8.0.8 AAX context-layout correction.
# JUCEAlgorithmContext always contains MIDI node pointer slots. If the plug-in
# does not support MIDI, JUCE 8.0.8 skips registering those fields, leaving
# gaps before pluginInstance/preparedFlag. Register private placeholder slots;
# JUCE's AAX callback passes nullptr for unsupported MIDI directions.

set(_ajerry_aax_wrapper "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/modules/juce_audio_plugin_client/juce_audio_plugin_client_AAX.cpp")

if(NOT EXISTS "${_ajerry_aax_wrapper}")
    message(FATAL_ERROR "AAX compatibility patch: JUCE 8.0.8 AAX wrapper not found at ${_ajerry_aax_wrapper}")
endif()

file(READ "${_ajerry_aax_wrapper}" _ajerry_aax_source)
string(REPLACE "\r\n" "\n" _ajerry_aax_source "${_ajerry_aax_source}")

set(_ajerry_aax_old [=[
        if (supportsMidiInput (processor))
            check (desc.AddMIDINode (JUCEAlgorithmIDs::midiNodeIn, AAX_eMIDINodeType_LocalInput,
                                     JucePlugin_Name, 0xffff));

        if (supportsMidiOutput (processor))
            check (desc.AddMIDINode (JUCEAlgorithmIDs::midiNodeOut, AAX_eMIDINodeType_LocalOutput,
                                     JucePlugin_Name " Out", 0xffff));
]=])

set(_ajerry_aax_new [=[
        if (supportsMidiInput (processor))
            check (desc.AddMIDINode (JUCEAlgorithmIDs::midiNodeIn, AAX_eMIDINodeType_LocalInput,
                                     JucePlugin_Name, 0xffff));
        else
            check (desc.AddPrivateData (JUCEAlgorithmIDs::midiNodeIn, sizeof (AAX_IMIDINode*)));

        if (supportsMidiOutput (processor))
            check (desc.AddMIDINode (JUCEAlgorithmIDs::midiNodeOut, AAX_eMIDINodeType_LocalOutput,
                                     JucePlugin_Name " Out", 0xffff));
        else
            check (desc.AddPrivateData (JUCEAlgorithmIDs::midiNodeOut, sizeof (AAX_IMIDINode*)));
]=])

string(FIND "${_ajerry_aax_source}" "${_ajerry_aax_old}" _ajerry_aax_patch_position)

if(_ajerry_aax_patch_position GREATER_EQUAL 0)
    string(REPLACE "${_ajerry_aax_old}" "${_ajerry_aax_new}" _ajerry_aax_source "${_ajerry_aax_source}")
    file(WRITE "${_ajerry_aax_wrapper}" "${_ajerry_aax_source}")
    message(STATUS "Applied AJERRY AAX algorithm-context gap correction to JUCE 8.0.8")
else()
    string(FIND "${_ajerry_aax_source}" "AddPrivateData (JUCEAlgorithmIDs::midiNodeIn" _ajerry_aax_midi_in_position)
    string(FIND "${_ajerry_aax_source}" "AddPrivateData (JUCEAlgorithmIDs::midiNodeOut" _ajerry_aax_midi_out_position)
    if(_ajerry_aax_midi_in_position GREATER_EQUAL 0 AND _ajerry_aax_midi_out_position GREATER_EQUAL 0)
        message(STATUS "AJERRY AAX algorithm-context gap correction is already applied")
    else()
        message(FATAL_ERROR "AAX compatibility patch refused: JUCE AAX wrapper does not match the expected JUCE 8.0.8 source. No source was changed.")
    endif()
endif()
    message(FATAL_ERROR "AAX compatibility patch refused: JUCE AAX wrapper does not match the expected JUCE 8.0.8 source. No source was changed.")
endif()
