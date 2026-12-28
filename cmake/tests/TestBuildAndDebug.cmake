# Included from the root CMakeLists.txt in registration order.
        if(Python3_Interpreter_FOUND)
          foreach(case IN ITEMS basic cache failure link_failure external concurrent options link_cache link_cache_failure)
            add_test(NAME compiler_parallel_build_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_parallel_build.py"
              "$<TARGET_FILE:UltimaBuild>" "${case}")
          endforeach()
          foreach(case IN ITEMS object optimized cache reject naked direct parallel scalars scopes optimized_vars mixed_signature wide_signature pointers fixed_arrays borrowed_arrays aggregate_shapes composite_layout recursive_composite union_composite wide_composite partial_composite enum_types enum_shapes callback_types callback_cycle wide_callback simd_vectors simd_masks simd_shapes simd_signatures storage_globals storage_persist storage_tls storage_shapes constant_globals constant_locals constant_no_storage)
            if((case STREQUAL "direct" OR case STREQUAL "parallel") AND NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32))
              continue()
            endif()
            add_test(NAME compiler_debug_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_info.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${case}")
          endforeach()
          if(WIN32)
            add_test(NAME compiler_debug_pdb_failure COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_info.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" pdb_failure)
          endif()
          add_executable(ultima_pdb_publication_fixture tests/pdb_publication_fixture.c
            src/driver/compiler_pdb.c src/common/compiler_arena.c src/driver/compiler_object_cache.c)
          target_include_directories(ultima_pdb_publication_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          target_link_libraries(ultima_pdb_publication_fixture PRIVATE ${CMAKE_DL_LIBS})
          add_test(NAME compiler_debug_pdb_publication COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pdb_publication.py"
            "$<TARGET_FILE:ultima_pdb_publication_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_debug_pdb_publication PROPERTIES SKIP_RETURN_CODE 77)
          add_test(NAME compiler_link_cache_coff_archive COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_coff_link_dependencies.py"
            "$<TARGET_FILE:ultima_pdb_publication_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_link_cache_coff_archive PROPERTIES SKIP_RETURN_CODE 77)
          if(WIN32)
            add_test(NAME compiler_link_cache_coff_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_coff_link_dependencies.py"
              "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" native)
            set_tests_properties(compiler_link_cache_coff_native PROPERTIES SKIP_RETURN_CODE 77)
          endif()
          foreach(case IN ITEMS object cache reject cross_unit dispatch link_cache failure)
            add_test(NAME compiler_lto_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" "${case}")
            set_tests_properties(compiler_lto_${case} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          foreach(case IN ITEMS object cache reject cross_unit dispatch link_cache failure backend_cache)
            add_test(NAME compiler_thinlto_${case} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto.py"
              "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:UltimaBuild>" "${CMAKE_C_COMPILER}" "${case}" "--lto=thin")
            set_tests_properties(compiler_thinlto_${case} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
            foreach(mode IN ITEMS full thin)
              if(mode STREQUAL "thin")
                set(debug_lto_flag "--lto=thin")
              else()
                set(debug_lto_flag "--lto")
              endif()
              add_test(NAME compiler_debug_lto_${mode} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_lto.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${CMAKE_C_COMPILER}" "${debug_lto_flag}" ultima)
              set_tests_properties(compiler_debug_lto_${mode} PROPERTIES SKIP_RETURN_CODE 77)
              if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                add_test(NAME compiler_debug_lto_driver_${mode} COMMAND "${Python3_EXECUTABLE}"
                  "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_lto.py"
                  "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>" "${CMAKE_C_COMPILER}" "${debug_lto_flag}" worker)
                set_tests_properties(compiler_debug_lto_driver_${mode} PROPERTIES SKIP_RETURN_CODE 77)
              endif()
            endforeach()
          endif()
          add_executable(ultima_thinlto_serializer_fixture tests/thinlto_serializer_fixture.c
            src/driver/compiler_thinlto.c src/common/compiler_arena.c)
          target_include_directories(ultima_thinlto_serializer_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          add_test(NAME compiler_thinlto_serializer COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_thinlto_serializer.py"
            "$<TARGET_FILE:ultima_thinlto_serializer_fixture>" "${CMAKE_C_COMPILER}")
          set_tests_properties(compiler_thinlto_serializer PROPERTIES SKIP_RETURN_CODE 77)
          foreach(mode IN ITEMS ultima profile)
            add_test(NAME compiler_persistent_workers_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persistent_workers.py" "${mode}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          endforeach()
          add_test(NAME compiler_worker_notifications_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_notifications.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_worker_notifications_ultima PROPERTIES TIMEOUT 90)
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_test(NAME compiler_worker_ipc_ultima COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_ipc.py" ultima
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
            set_tests_properties(compiler_worker_ipc_ultima PROPERTIES TIMEOUT 120)
          elseif(WIN32)
            add_executable(ultima_worker_pipe_fixture tests/worker_pipe_fixture.c src/common/compiler_arena.c)
            target_include_directories(ultima_worker_pipe_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            add_test(NAME compiler_worker_ipc_windows COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_pipe.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "$<TARGET_FILE:ultima_worker_pipe_fixture>")
            set_tests_properties(compiler_worker_ipc_windows PROPERTIES TIMEOUT 240)
          endif()
          add_test(NAME compiler_daemon_session_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_session.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_session_ultima PROPERTIES TIMEOUT 180)
          add_test(NAME compiler_daemon_broker_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_broker.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_broker_ultima PROPERTIES TIMEOUT 240)
          add_test(NAME compiler_daemon_lifecycle_ultima COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_lifecycle.py" ultima
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_daemon_lifecycle_ultima PROPERTIES TIMEOUT 240)
          add_test(NAME compiler_engine_benchmark_oracle COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" oracle)
          add_test(NAME compiler_engine_benchmark_native COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" native
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
            add_test(NAME compiler_engine_benchmark_pgo COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_engine_benchmark.py" pgo
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${CMAKE_C_COMPILER}")
            set_tests_properties(compiler_engine_benchmark_pgo PROPERTIES SKIP_RETURN_CODE 77)
          endif()
          add_executable(ultima_pgo_cache_fixture tests/pgo_cache_fixture.c
            src/driver/compiler_object_cache.c src/common/compiler_arena.c)
          target_include_directories(ultima_pgo_cache_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" ${LLVM_INCLUDE_DIRS})
          target_compile_definitions(ultima_pgo_cache_fixture PRIVATE ${LLVM_DEFINITIONS})
          target_link_libraries(ultima_pgo_cache_fixture PRIVATE LLVM-C ${CMAKE_DL_LIBS})
          add_dependencies(ultima_pgo_cache_fixture Ultima)
          add_test(NAME compiler_pgo_cache_keys COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo_cache.py"
            "$<TARGET_FILE:ultima_pgo_cache_fixture>" "${CMAKE_C_COMPILER}")
          add_executable(ultima_pgo_serializer_fixture tests/pgo_serializer_fixture.c
            src/driver/compiler_thinlto.c src/common/compiler_arena.c)
          target_include_directories(ultima_pgo_serializer_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
          add_test(NAME compiler_pgo_serializer COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" serializer "${CMAKE_C_COMPILER}"
            "$<TARGET_FILE:ultima_pgo_serializer_fixture>")
          set_tests_properties(compiler_pgo_serializer PROPERTIES SKIP_RETURN_CODE 77)
          add_test(NAME compiler_pgo_integration COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" ultima "${CMAKE_C_COMPILER}"
            "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>")
          set_tests_properties(compiler_pgo_integration PROPERTIES SKIP_RETURN_CODE 77)
          foreach(mode IN ITEMS full thin)
            add_test(NAME compiler_pgo_serializer_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" serializer "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:ultima_pgo_serializer_fixture>" "${mode}")
            add_test(NAME compiler_pgo_integration_${mode} COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" ultima "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:Ultima>" "${mode}")
            set_tests_properties(compiler_pgo_serializer_${mode} compiler_pgo_integration_${mode} PROPERTIES SKIP_RETURN_CODE 77)
          endforeach()
          if(UNIX)
            add_executable(ultima_build_worker_fixture tests/build_worker_fixture.c src/common/compiler_arena.c)
            target_include_directories(ultima_build_worker_fixture PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
            target_compile_definitions(ultima_build_worker_fixture PRIVATE
                TEST_CLANG="${CMAKE_C_COMPILER}")
            add_test(NAME compiler_pgo_driver COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" worker "${CMAKE_C_COMPILER}"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_pgo_driver PROPERTIES SKIP_RETURN_CODE 77)
            foreach(mode IN ITEMS full thin)
              add_test(NAME compiler_pgo_driver_${mode} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pgo.py" worker "${CMAKE_C_COMPILER}"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>" "${mode}")
              set_tests_properties(compiler_pgo_driver_${mode} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_debug_driver COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_debug_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            endif()
            add_test(NAME compiler_persistent_workers_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_persistent_workers.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            add_test(NAME compiler_daemon_session_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_session.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_session_native PROPERTIES TIMEOUT 180)
            add_test(NAME compiler_daemon_broker_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_broker.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_broker_native PROPERTIES TIMEOUT 240)
            add_test(NAME compiler_daemon_lifecycle_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_daemon_lifecycle.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_daemon_lifecycle_native PROPERTIES TIMEOUT 240)
            add_test(NAME compiler_worker_notifications_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_notifications.py" worker
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            set_tests_properties(compiler_worker_notifications_native PROPERTIES TIMEOUT 90)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_worker_ipc_native COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_worker_ipc.py" worker
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
              set_tests_properties(compiler_worker_ipc_native PROPERTIES TIMEOUT 120)
            endif()
            add_test(NAME compiler_dynamic_workers_native COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dynamic_workers.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            add_test(NAME compiler_parallel_build_scheduler COMMAND "${Python3_EXECUTABLE}"
              "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_build_scheduler.py"
              "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>")
            foreach(case IN ITEMS cross_unit cache failure)
              add_test(NAME compiler_lto_driver_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_lto_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
              set_tests_properties(compiler_lto_driver_${case} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            foreach(case IN ITEMS backend modes failure)
              add_test(NAME compiler_thinlto_driver_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_thinlto_driver.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
              set_tests_properties(compiler_thinlto_driver_${case} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
              add_test(NAME compiler_link_cache_automatic COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_link_cache.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" automatic)
              set_tests_properties(compiler_link_cache_automatic PROPERTIES SKIP_RETURN_CODE 77)
            endif()
            foreach(case IN ITEMS basic invalidation output corruption external bypass failure concurrent)
              add_test(NAME compiler_link_cache_${case} COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_link_cache.py"
                "$<TARGET_FILE:UltimaBuild>" "$<TARGET_FILE:ultima_build_worker_fixture>"
                "${CMAKE_C_COMPILER}" "${case}")
            endforeach()
          endif()
        endif()

