find_package(CURL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(SQLite3 QUIET)

add_library(stockdata_pugixml STATIC "${PROJECT_SOURCE_DIR}/../third_party/pugixml/pugixml.cpp")
target_include_directories(stockdata_pugixml PUBLIC "${PROJECT_SOURCE_DIR}/../third_party/pugixml")

add_library(stockdata_engine STATIC
    src/BSEProvider.cpp src/DataCache.cpp src/HttpClient.cpp src/NSEParsers.cpp
    src/NSEProvider.cpp src/StockData.cpp src/StockDataEngine.cpp src/Util.cpp
    src/ZipReader.cpp)
target_compile_features(stockdata_engine PUBLIC cxx_std_17)
target_include_directories(stockdata_engine PUBLIC include "${PROJECT_SOURCE_DIR}/../third_party")
target_link_libraries(stockdata_engine PUBLIC CURL::libcurl ZLIB::ZLIB stockdata_pugixml)
if(SQLite3_FOUND)
    target_link_libraries(stockdata_engine PRIVATE SQLite3::SQLite3)
    target_compile_definitions(stockdata_engine PRIVATE STOCKDATA_HAVE_SQLITE=1)
endif()

option(STOCKDATA_BUILD_DIAGNOSTICS "Build small live-data inspection tools" OFF)
if(STOCKDATA_BUILD_DIAGNOSTICS)
    add_executable(stockdata_inspect_financial_dates examples/inspect_financial_dates.cpp)
    target_link_libraries(stockdata_inspect_financial_dates PRIVATE stockdata_engine)
endif()
