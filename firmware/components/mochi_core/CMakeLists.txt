idf_component_register(
    SRCS
        "../../../core/assets/food_registry.cpp"
        "../../../core/assets/pet_registry.cpp"
        "../../../core/engine/pet_state.cpp"
        "../../../core/games/game_registry.cpp"
        "../../../core/games/guess_lr_game.cpp"
        "../../../core/games/mochi_vm.cpp"
        "../../../core/app.cpp"
    INCLUDE_DIRS
        "../../.."
        "../../../core"
)

target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -Wall -Wextra)
