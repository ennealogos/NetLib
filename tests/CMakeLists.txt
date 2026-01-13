add_executable(testChannel testChannel.cc)
target_link_libraries(testChannel netlib pthread)

add_executable(testLogger testLogger.cc)
target_link_libraries(testLogger netlib pthread)