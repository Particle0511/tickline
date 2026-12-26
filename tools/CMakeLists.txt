add_executable(itch_replay itch_replay.cpp)
target_link_libraries(itch_replay PRIVATE tickline)

add_executable(book_bench book_bench.cpp)
target_link_libraries(book_bench PRIVATE tickline)

add_executable(gen_feed gen_feed.cpp)
target_link_libraries(gen_feed PRIVATE tickline_options)

add_executable(book_profile book_profile.cpp)
target_link_libraries(book_profile PRIVATE tickline)

add_executable(pipeline_bench pipeline_bench.cpp)
target_link_libraries(pipeline_bench PRIVATE tickline)

add_executable(jitter_probe jitter_probe.cpp)
target_link_libraries(jitter_probe PRIVATE tickline_options)

add_executable(pipeline_e2e pipeline_e2e.cpp)
target_link_libraries(pipeline_e2e PRIVATE tickline)

add_executable(backtest backtest.cpp)
target_link_libraries(backtest PRIVATE tickline)

add_executable(queue_probe queue_probe.cpp)
target_link_libraries(queue_probe PRIVATE tickline)