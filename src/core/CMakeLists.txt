add_library(osm_core STATIC
    cleaner/osmcleaner.cpp
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonexporter.cpp
    stats/osmstats.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
