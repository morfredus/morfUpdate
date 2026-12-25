# Tests du contrat morfUpdate (etats + reconciliation self-update).
add_executable(morfupdate-contract-test contract_test.cpp)
target_link_libraries(morfupdate-contract-test PRIVATE morfUpdate::morfUpdate Qt6::Core)
if(MSVC)
    target_compile_options(morfupdate-contract-test PRIVATE /utf-8)
endif()
add_test(NAME morfupdate-contract COMMAND morfupdate-contract-test)

# Tests de CloneUpdater (outils a clone git) : banc git reel, necessite git dans le PATH.
add_executable(morfupdate-clone-test clone_test.cpp ../agent/CloneUpdater.cpp ../agent/CloneUpdater.h)
target_include_directories(morfupdate-clone-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../agent)
target_link_libraries(morfupdate-clone-test PRIVATE morfUpdate::morfUpdate Qt6::Core)
if(MSVC)
    target_compile_options(morfupdate-clone-test PRIVATE /utf-8)
endif()
add_test(NAME morfupdate-clone COMMAND morfupdate-clone-test)

add_executable(morfupdate-locator-test locator_test.cpp)
target_link_libraries(morfupdate-locator-test PRIVATE morfUpdate::morfUpdate Qt6::Core Qt6::Network)
add_test(NAME morfupdate-locator COMMAND morfupdate-locator-test)
