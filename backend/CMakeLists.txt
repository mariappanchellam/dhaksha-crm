cmake_minimum_required(VERSION 3.21)
project(DhakshaCrm VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Sql HttpServer)
qt_standard_project_setup(REQUIRES 6.5)

# Crypto shared with Dhaksha_Inventory (Monocypher + thin Qt wrapper), copied unchanged so
# that existing accounts and their keys keep working.
add_library(dhaksha_crypto STATIC
    third_party/monocypher/monocypher.c
    shared/crypto.cpp shared/crypto.h)
target_include_directories(dhaksha_crypto PUBLIC shared third_party/monocypher)
target_link_libraries(dhaksha_crypto PUBLIC Qt6::Core)
set_source_files_properties(third_party/monocypher/monocypher.c PROPERTIES SKIP_AUTOMOC ON)

qt_add_executable(dhaksha_crm_server
    server/main.cpp
    server/ApiServer.cpp server/ApiServer.h
    server/Db.cpp server/Db.h
    server/InventoryImport.cpp server/InventoryImport.h
    server/RoutesMasters.cpp
    server/PriceImport.cpp server/PriceImport.h
    server/MastersImport.cpp server/MastersImport.h
    server/PartArt.cpp server/PartArt.h
    server/FirstBatch.cpp server/FirstBatch.h
    server/XlsxReader.cpp server/XlsxReader.h
    third_party/miniz/miniz.c
    server/RoutesCrash.cpp
    server/RoutesInventory.cpp
    server/RoutesInvoice.cpp
    server/RoutesPartsInvoice.cpp)
target_include_directories(dhaksha_crm_server PRIVATE third_party/miniz)
set_source_files_properties(third_party/miniz/miniz.c PROPERTIES SKIP_AUTOMOC ON)
target_link_libraries(dhaksha_crm_server PRIVATE dhaksha_crypto Qt6::Network Qt6::Sql Qt6::HttpServer)
set_target_properties(dhaksha_crm_server PROPERTIES WIN32_EXECUTABLE FALSE)

# Command-line helper: derives the key pair from a user name and password and signs the
# register / login texts. Used by the tests and for creating the first super admin.
qt_add_executable(crm_keytool tools/keytool.cpp)
target_link_libraries(crm_keytool PRIVATE dhaksha_crypto)
set_target_properties(crm_keytool PROPERTIES WIN32_EXECUTABLE FALSE)
