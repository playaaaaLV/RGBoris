# The device support of OpenRGB (third_party/openrgb, see RGBORIS.md there), built as a static library with
# OpenRGB's own Windows settings (ANSI Win32, C++17), apart from the rest of RGBoris. Our bridge to it,
# src/devices/openrgb_bridge.cpp, is compiled here too, so OpenRGB's headers never meet RGBoris's UNICODE build.

set(OPENRGB_DIR ${CMAKE_SOURCE_DIR}/third_party/openrgb)
# Some 300 include folders under a long path: the compiler gets them through response files, not the command line
# (Windows limits a command line to 32K characters).
set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON)  # in this folder only: the linker of RGBoris.exe misreads them

# Controllers: every .cpp but the ones for other systems (files named *_Linux*, *_FreeBSD*, *_MacOS* unless they
# are also *_Windows*), QMK keyboards (they need Qt) and Philips Hue (needs mbedtls).
file(GLOB_RECURSE OPENRGB_CONTROLLER_CPP CONFIGURE_DEPENDS ${OPENRGB_DIR}/Controllers/*.cpp)
file(GLOB_RECURSE OPENRGB_CONTROLLER_H CONFIGURE_DEPENDS ${OPENRGB_DIR}/Controllers/*.h)
set(OPENRGB_SOURCES)
foreach(f ${OPENRGB_CONTROLLER_CPP})
  get_filename_component(n ${f} NAME)
  if(f MATCHES "/QMKController/" OR f MATCHES "/PhilipsHueController/")
    continue()
  endif()
  # Included by SinowealthControllerDetect.cpp itself (#include "GenesisXenon200Controller.cpp").
  if(n STREQUAL "GenesisXenon200Controller.cpp")
    continue()
  endif()
  if(n MATCHES "_Windows" OR NOT n MATCHES "_(Linux|FreeBSD|MacOS)")
    list(APPEND OPENRGB_SOURCES ${f})
  endif()
endforeach()
set(OPENRGB_INCLUDES)
foreach(f ${OPENRGB_CONTROLLER_H})
  get_filename_component(d ${f} DIRECTORY)
  list(APPEND OPENRGB_INCLUDES ${d})
endforeach()
list(REMOVE_DUPLICATES OPENRGB_INCLUDES)

list(APPEND OPENRGB_SOURCES
  ${OPENRGB_DIR}/DetectionManager.cpp
  ${OPENRGB_DIR}/dmiinfo/dmiinfo.cpp
  ${OPENRGB_DIR}/JsonUtils.cpp
  ${OPENRGB_DIR}/LogManager.cpp
  ${OPENRGB_DIR}/NetworkClient.cpp
  ${OPENRGB_DIR}/NetworkProtocol.cpp
  ${OPENRGB_DIR}/NetworkServer.cpp
  ${OPENRGB_DIR}/ProfileManager.cpp
  ${OPENRGB_DIR}/ResourceManager.cpp
  ${OPENRGB_DIR}/SPDAccessor/DDR4DirectAccessor.cpp
  ${OPENRGB_DIR}/SPDAccessor/DDR5DirectAccessor.cpp
  ${OPENRGB_DIR}/SPDAccessor/SPDAccessor.cpp
  ${OPENRGB_DIR}/SPDAccessor/SPDDetector.cpp
  ${OPENRGB_DIR}/SPDAccessor/SPDWrapper.cpp
  ${OPENRGB_DIR}/SettingsManager.cpp
  ${OPENRGB_DIR}/i2c_smbus/i2c_smbus.cpp
  ${OPENRGB_DIR}/i2c_tools/i2c_tools.cpp
  ${OPENRGB_DIR}/interop/DeviceGuard.cpp
  ${OPENRGB_DIR}/interop/DeviceGuardLock.cpp
  ${OPENRGB_DIR}/interop/DeviceGuardManager.cpp
  ${OPENRGB_DIR}/net_port/net_port.cpp
  ${OPENRGB_DIR}/serial_port/serial_port.cpp
  ${OPENRGB_DIR}/MathUtils.cpp
  ${OPENRGB_DIR}/StringUtils.cpp
  ${OPENRGB_DIR}/AutoStart/AutoStart.cpp
  ${OPENRGB_DIR}/AutoStart/AutoStart-Windows.cpp
  ${OPENRGB_DIR}/KeyboardLayoutManager/KeyboardLayoutManager.cpp
  ${OPENRGB_DIR}/RGBController/RGBController.cpp
  ${OPENRGB_DIR}/RGBController/RGBController_Dummy.cpp
  ${OPENRGB_DIR}/RGBController/RGBControllerKeyNames.cpp
  ${OPENRGB_DIR}/RGBController/RGBController_Network.cpp
  ${OPENRGB_DIR}/RGBController/RGBController_Virtual.cpp
  ${OPENRGB_DIR}/dependencies/libe131/src/e131.c
  ${OPENRGB_DIR}/dependencies/NVFC/nvapi.cpp
  ${OPENRGB_DIR}/i2c_smbus/Windows/i2c_smbus_amdadl.cpp
  ${OPENRGB_DIR}/i2c_smbus/Windows/i2c_smbus_nvapi.cpp
  ${OPENRGB_DIR}/i2c_smbus/Windows/i2c_smbus_pawnio.cpp
  ${OPENRGB_DIR}/super_io/super_io_pawnio.cpp
  ${OPENRGB_DIR}/scsiapi/scsiapi_windows.c
  ${OPENRGB_DIR}/serial_port/find_usb_serial_port_win.cpp
  ${OPENRGB_DIR}/wmi/wmi.cpp
  ${OPENRGB_DIR}/qt/hsv.cpp
  # RGBoris side
  ${CMAKE_SOURCE_DIR}/src/devices/openrgb_bridge.cpp
  ${CMAKE_SOURCE_DIR}/src/devices/openrgb_hid_filter.cpp
)

add_library(openrgb_core STATIC ${OPENRGB_SOURCES})
target_include_directories(openrgb_core PRIVATE
  ${OPENRGB_INCLUDES}
  ${OPENRGB_DIR}
  ${OPENRGB_DIR}/dependencies/CRCpp
  ${OPENRGB_DIR}/dependencies/httplib
  ${OPENRGB_DIR}/dependencies/json
  ${OPENRGB_DIR}/dependencies/mdns
  ${OPENRGB_DIR}/dependencies/stb
  ${OPENRGB_DIR}/dependencies/libe131/src
  ${OPENRGB_DIR}/dependencies/display-library/include
  ${OPENRGB_DIR}/dependencies/hidapi-hotplug-win/include
  ${OPENRGB_DIR}/dependencies/libusb-1.0.27/include
  ${OPENRGB_DIR}/dependencies/NVFC
  ${OPENRGB_DIR}/dependencies/PawnIO
  ${OPENRGB_DIR}/dmiinfo
  ${OPENRGB_DIR}/hidapi_wrapper
  ${OPENRGB_DIR}/i2c_smbus
  ${OPENRGB_DIR}/i2c_smbus/Windows
  ${OPENRGB_DIR}/i2c_tools
  ${OPENRGB_DIR}/interop
  ${OPENRGB_DIR}/net_port
  ${OPENRGB_DIR}/pci_ids
  ${OPENRGB_DIR}/scsiapi
  ${OPENRGB_DIR}/serial_port
  ${OPENRGB_DIR}/super_io
  ${OPENRGB_DIR}/wmi
  ${OPENRGB_DIR}/AutoStart
  ${OPENRGB_DIR}/KeyboardLayoutManager
  ${OPENRGB_DIR}/RGBController
  ${OPENRGB_DIR}/SPDAccessor
  ${OPENRGB_DIR}/SuspendResume
  ${OPENRGB_DIR}/qt
  ${CMAKE_SOURCE_DIR}/src
)
target_compile_definitions(openrgb_core PRIVATE
  _MBCS WIN32 _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS WIN32_LEAN_AND_MEAN
  HID_HOTPLUG_ENABLED=0
  VERSION_STRING="1.1" BUILDDATE_STRING="" GIT_COMMIT_ID="" GIT_COMMIT_DATE="" GIT_BRANCH="release_1.1"
  # Every HID list OpenRGB asks for goes through RGBoris's filter (openrgb_hid_filter.cpp).
  hid_enumerate=rgboris_hid_enumerate
)
set_target_properties(openrgb_core PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_options(openrgb_core PRIVATE /utf-8 /EHsc /bigobj /W0)
target_precompile_headers(openrgb_core PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${OPENRGB_DIR}/precompiled_header.h>")
set_source_files_properties(${CMAKE_SOURCE_DIR}/src/devices/openrgb_hid_filter.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

target_link_libraries(openrgb_core PUBLIC
  ${OPENRGB_DIR}/dependencies/hidapi-hotplug-win/x64/hidapi-hotplug.lib
  ${OPENRGB_DIR}/dependencies/libusb-1.0.27/VS2019/MS64/dll/libusb-1.0.lib
  ${OPENRGB_DIR}/dependencies/PawnIO/PawnIOLib.lib
  ws2_32 iphlpapi wbemuuid setupapi cfgmgr32 winhttp bcrypt)

# DLLs and PawnIO modules OpenRGB loads at run time, next to RGBoris.exe.
set(OPENRGB_RUNTIME
  ${OPENRGB_DIR}/dependencies/hidapi-hotplug-win/x64/hidapi-hotplug.dll
  ${OPENRGB_DIR}/dependencies/libusb-1.0.27/VS2019/MS64/dll/libusb-1.0.dll
  ${OPENRGB_DIR}/dependencies/PawnIO/PawnIOLib.dll
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/SmbusPIIX4.bin
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/SmbusI801.bin
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/SmbusIntelSkylakeIMC.bin
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/SmbusNCT6793.bin
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/LpcIO.bin
  ${OPENRGB_DIR}/dependencies/PawnIO/modules/LedsValve.bin
  PARENT_SCOPE
)
