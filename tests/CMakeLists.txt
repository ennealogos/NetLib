add_executable(testChannel testChannel.cc)
target_link_libraries(testChannel netlib pthread)

add_executable(testLogger testLogger.cc)
target_link_libraries(testLogger netlib pthread)

add_executable(testPoller testPoller.cc)
target_link_libraries(testPoller netlib pthread)

add_executable(testEventLoop testEventLoop.cc)
target_link_libraries(testEventLoop netlib pthread)

add_executable(testBuffer testBuffer.cc)
target_link_libraries(testBuffer netlib pthread)

add_executable(testTcpConnection testTcpConnection.cc)
target_link_libraries(testTcpConnection netlib pthread)

add_executable(testTcpServer testTcpServer.cc)
target_link_libraries(testTcpServer netlib pthread)