add_library(osm_core STATIC
    model/osmdata.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
