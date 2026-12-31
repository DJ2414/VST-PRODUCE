cmake_minimum_required(VERSION 3.22)
project(VST_PRODUCE VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(ORT_DIR "" CACHE PATH "Carpeta de onnxruntime-win-x64")
if(NOT EXISTS "${ORT_DIR}/lib/onnxruntime.lib")
  message(FATAL_ERROR "Indica -DORT_DIR=...")
endif()
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(VstProduce
  COMPANY_NAME "EL TORO PRODUCE" PRODUCT_NAME "VST PRODUCE"
  PLUGIN_MANUFACTURER_CODE Etpr PLUGIN_CODE Vstp
  FORMATS VST3 Standalone)
target_sources(VstProduce PRIVATE Source/Plugin.cpp)
target_include_directories(VstProduce PRIVATE "${ORT_DIR}/include")
target_compile_definitions(VstProduce PUBLIC JUCE_USE_MP3AUDIOFORMAT=1
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 ORT_API_MANUAL_INIT)
if(MSVC)
  target_compile_options(VstProduce PUBLIC /utf-8)
  target_link_options(VstProduce PUBLIC /DELAYLOAD:onnxruntime.dll)
endif()
target_link_libraries(VstProduce PRIVATE juce::juce_audio_utils PUBLIC
  "${ORT_DIR}/lib/onnxruntime.lib" delayimp juce::juce_recommended_config_flags)
foreach(t VstProduce_VST3 VstProduce_Standalone)
  add_custom_command(TARGET ${t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${ORT_DIR}/lib/onnxruntime.dll" "$<TARGET_FILE_DIR:${t}>")
endforeach()

juce_generate_juce_header(VstProduce)
target_compile_definitions(VstProduce PUBLIC DONT_SET_USING_JUCE_NAMESPACE=1)
