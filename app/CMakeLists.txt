# Dhaksha CRM application: one Qt Quick user interface, built for Android (dealers,
# technicians, customers in the field) and for Windows / Linux desktops (offices).
#   desktop:  cmake -S app -B build/app -G Ninja -DCMAKE_PREFIX_PATH=~/Qt/6.11.1/gcc_64
#   Android:  scripts/build_android.sh        Windows installer: scripts/build_windows.sh
cmake_minimum_required(VERSION 3.21)
project(DhakshaCrmApp VERSION 1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT DEFINED CRM_APP_VERSION_CODE)
    set(CRM_APP_VERSION_CODE 1)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Svg Network Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.5)

# The same login crypto as the server (password -> Ed25519 key, never sent).
set(_backend ${CMAKE_CURRENT_SOURCE_DIR}/../backend)
add_library(dhaksha_crypto STATIC ${_backend}/third_party/monocypher/monocypher.c ${_backend}/shared/crypto.cpp ${_backend}/shared/crypto.h)
target_include_directories(dhaksha_crypto PUBLIC ${_backend}/shared ${_backend}/third_party/monocypher)
target_link_libraries(dhaksha_crypto PUBLIC Qt6::Core)
set_source_files_properties(${_backend}/third_party/monocypher/monocypher.c PROPERTIES SKIP_AUTOMOC ON)

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set(_qml_files
    Main.qml Theme.qml Btn.qml StatCard.qml LoginPage.qml HomePage.qml Card.qml Badge.qml KeyValue.qml Field.qml Pick.qml FormDialog.qml
    PageBase.qml ListPage.qml LinesEditor.qml DashboardPage.qml CrashListPage.qml CrashPage.qml ReportCrashPage.qml InspectionPage.qml
    StockPage.qml PartsRequestsPage.qml NewPartsRequestPage.qml TransfersPage.qml PartsInvoiceListPage.qml PartsInvoicePage.qml InvoiceListPage.qml InvoicePage.qml PaymentsPage.qml
    PricesPage.qml MastersPage.qml UsersPage.qml NotificationsPage.qml SettingsPage.qml)
foreach(_f ${_qml_files})
    set_source_files_properties(qml/${_f} PROPERTIES QT_RESOURCE_ALIAS ${_f})
    list(APPEND _qml_paths qml/${_f})
endforeach()

# The user interface is a library so that the UI test loads exactly what the app ships.
qt_add_library(crm_ui STATIC)
qt_add_qml_module(crm_ui
    URI DhakshaCrm
    VERSION 1.0
    SOURCES Api.cpp Api.h
    QML_FILES ${_qml_paths})
target_link_libraries(crm_ui PUBLIC dhaksha_crypto Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2)
target_compile_definitions(crm_ui PRIVATE CRM_APP_VERSION="${PROJECT_VERSION}.${CRM_APP_VERSION_CODE}")

set(_win_rc)
if(WIN32)
    set(_win_rc windows/app.rc)
endif()
qt_add_executable(dhaksha_crm main.cpp ${_win_rc})
target_link_libraries(dhaksha_crm PRIVATE crm_ui crm_uiplugin Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)
set_target_properties(dhaksha_crm PROPERTIES WIN32_EXECUTABLE TRUE)
# Pictures of materials: drawn illustrations are SVG, uploaded photos JPEG or PNG. In the browser
# build the plug-ins are linked in; elsewhere the deploy scripts put them beside the program.
target_link_libraries(dhaksha_crm PRIVATE Qt6::Svg)
qt_import_plugins(dhaksha_crm INCLUDE Qt6::QSvgPlugin Qt6::QJpegPlugin)

if(EMSCRIPTEN)
    # Browser version (scripts/build_web.sh). The password-to-key step (Argon2) needs working memory on top of the UI.
    target_link_options(dhaksha_crm PRIVATE -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB)
endif()

if(ANDROID)
    # HTTPS on Android needs the OpenSSL libraries packaged inside the APK.
    include(FetchContent)
    FetchContent_Declare(android_openssl
        URL https://github.com/KDAB/android_openssl/archive/refs/heads/master.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(android_openssl)
    include(${android_openssl_SOURCE_DIR}/android_openssl.cmake)
    add_android_openssl_libraries(dhaksha_crm)
    set_target_properties(dhaksha_crm PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
        QT_ANDROID_PACKAGE_NAME "in.dhaksha.crm"
        QT_ANDROID_APP_NAME "Dhaksha CRM"
        QT_ANDROID_APP_ICON "@drawable/icon"
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}.${CRM_APP_VERSION_CODE}"
        QT_ANDROID_VERSION_CODE ${CRM_APP_VERSION_CODE})
endif()

if(NOT ANDROID AND NOT WIN32 AND NOT CMAKE_CROSSCOMPILING)
    option(CRM_APP_BUILD_TESTS "Build the user interface test" ON)
    if(CRM_APP_BUILD_TESTS)
        qt_add_executable(crm_ui_test tests/ui_test.cpp)
        target_link_libraries(crm_ui_test PRIVATE crm_ui crm_uiplugin Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)
    endif()
endif()
