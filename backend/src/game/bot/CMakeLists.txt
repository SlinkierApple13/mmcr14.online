add_library(mmcr_game_bot STATIC
    bot_driver.cc
    qingque_bot.cc
    shanten.cc)
add_library(mmcr::game_bot ALIAS mmcr_game_bot)
target_compile_features(mmcr_game_bot PUBLIC cxx_std_20)
target_link_libraries(mmcr_game_bot
    PUBLIC
        mmcr::game_engine
        mmcr::warnings)
