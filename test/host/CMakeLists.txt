cmake_minimum_required(VERSION 3.20)
project(KraxHostTests LANGUAGES C CXX)

enable_testing()
find_program(NODE_EXE node REQUIRED)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
get_filename_component(ROOT "../.." ABSOLUTE)
set(SRC "${ROOT}/src")
set(LGFX "${ROOT}/.pio/libdeps/cardputer-adv/LovyanGFX/src")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(SANITIZERS "Run with address and, where available, undefined behavior sanitizers" ON)

# Keep assertions active in every configuration. SDK fakes use them to
# detect invalid ownership, bus and display operations at the call site.
if(MSVC)
    add_compile_options(/UNDEBUG /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    if(SANITIZERS)
        foreach(lang C CXX)
            string(REPLACE "/RTC1" "" CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG}")
        endforeach()
        add_compile_options(/fsanitize=address)
        add_link_options(/INCREMENTAL:NO)
    endif()
else()
    add_compile_options(-UNDEBUG)
    if(SANITIZERS)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

function(krax_test name)
    cmake_parse_arguments(TEST "" "FIXTURES" "SOURCES;STUBS;LIBS" ${ARGN})
    add_executable(${name} ${TEST_SOURCES})
    target_include_directories(${name} PRIVATE ${TEST_STUBS} "${SRC}" "${ROOT}/include")
    target_link_libraries(${name} PRIVATE ${TEST_LIBS})
    if(NOT MSVC)
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
    endif()
    if(TEST_FIXTURES)
        add_test(NAME ${name} COMMAND "${NODE_EXE}" --experimental-strip-types
            "${CMAKE_CURRENT_SOURCE_DIR}/${TEST_FIXTURES}" "$<TARGET_FILE:${name}>")
    else()
        add_test(NAME ${name} COMMAND ${name})
    endif()
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1" TIMEOUT 90)
endfunction()

set(fonts ${SRC}/ui/SmoothFonts.cpp ${SRC}/ui/FontLookup.cpp)
set(hal ${SRC}/hal/Audio.cpp ${SRC}/hal/I2cBus.cpp ${SRC}/hal/Keyboard.cpp ${SRC}/hal/Power.cpp
    ${SRC}/hal/SettingsStore.cpp ${SRC}/hal/WifiCredsStore.cpp ${SRC}/services/SettingsService.cpp)
set(usb ${SRC}/core/UsbProvisioner.cpp ${SRC}/core/UsbAddons.cpp
    ${SRC}/core/UsbOta.cpp ${SRC}/core/OtaSession.cpp)

krax_test(core SOURCES ../test_core/test_main.cpp ${SRC}/core/DeviceClassifier.cpp)
krax_test(runtime SOURCES ../test_runtime/test_main.cpp FIXTURES ../test_runtime/fixtures.mjs)
krax_test(spectrum SOURCES spectrum.cpp ${SRC}/core/Spectrum.cpp)
krax_test(fonts SOURCES fonts.cpp ${fonts})
krax_test(boot SOURCES ota/boot.cpp ${SRC}/core/BootHealth.cpp STUBS ota/sdk)
krax_test(ota SOURCES ota/main.cpp ${SRC}/core/OtaSession.cpp STUBS ota/sdk)
krax_test(hal SOURCES hal/main.cpp ${hal} ${SRC}/hal/Imu.cpp STUBS hal/sdk)
target_compile_definitions(hal PRIVATE KRAX_LOG_LEVEL=0)
krax_test(usb SOURCES usb/main.cpp ${usb} STUBS usb/sdk ota/sdk ota)
add_test(NAME usb_roundtrip COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/usb/roundtrip.py" "$<TARGET_FILE:usb>")
set_tests_properties(usb_roundtrip PROPERTIES ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1" TIMEOUT 90)

# Compile the same QR encoder used on the board, rather than a stand-in.
if(NOT EXISTS "${LGFX}/lgfx/utility/lgfx_qrcode.c")
    message(FATAL_ERROR "Run pio run -e cardputer-adv from the repository root first")
endif()
add_library(qr STATIC "${LGFX}/lgfx/utility/lgfx_qrcode.c")
target_include_directories(qr PUBLIC "${LGFX}")
set(vm ${SRC}/vm/KraxVm.cpp ${SRC}/vm/KraxVmBuiltins.cpp ${SRC}/vm/KraxVmDrawing.cpp
    ${SRC}/vm/KraxVmFiles.cpp ${SRC}/vm/KraxVmMath.cpp)
krax_test(vm SOURCES vm/main.cpp ${vm} STUBS vm/stub LIBS qr FIXTURES vm/fixtures.mjs)
target_compile_definitions(vm PRIVATE KRAX_LOG_LEVEL=0)

krax_test(ui
    SOURCES ui/main.cpp ${fonts} ${hal} ${usb} ${vm} ${SRC}/vm/KraxVmRender.cpp
        ${SRC}/app/AppKernel.cpp ${SRC}/app/AppNavigation.cpp ${SRC}/app/AppDisplay.cpp
        ${SRC}/app/HomeView.cpp ${SRC}/app/CategoryView.cpp ${SRC}/app/SystemOverlays.cpp
        ${SRC}/modules/ModuleRegistry.cpp ${SRC}/modules/addons/AddonsModule.cpp
        ${SRC}/modules/addons/AddonsCatalog.cpp ${SRC}/modules/addons/AddonsUsb.cpp
        ${SRC}/modules/addons/AddonsView.cpp
        ${SRC}/modules/system/I2cScannerModule.cpp ${SRC}/modules/system/KeyTesterModule.cpp
        ${SRC}/modules/system/MicSpectrumModule.cpp ${SRC}/core/Spectrum.cpp
        ${SRC}/modules/system/PowerInfoModule.cpp ${SRC}/modules/system/SettingsModule.cpp
        ${SRC}/modules/system/SystemInfoModule.cpp ${SRC}/hal/Peripherals.cpp
        ${SRC}/ui/Icons.cpp ${SRC}/ui/Widgets.cpp ${SRC}/ui/Components.cpp ${SRC}/ui/DirtyCanvas.cpp
    STUBS ui/sdk hal/sdk LIBS qr FIXTURES ui/fixtures.mjs)
# Resolve real modules first, then reuse the CDC, LittleFS and IDF test doubles.
target_include_directories(ui PRIVATE usb/sdk ota/sdk ota)
