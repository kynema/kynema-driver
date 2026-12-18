target_sources(${KYNEMA_DRIVER_LIB_NAME} PRIVATE
  Module.h
  modules/ModuleAdapter.h
  modules/CfdModuleAdapter.h
  modules/Prescribed.h
  modules/Prescribed.cpp
  MPIUtilities.h
  Simulation.cpp
  Simulation.h
  ParallelPrinter.h
  MemoryUsage.h
  MemoryUsage.cpp)

if(KYNEMA_DRIVER_ENABLE_FMB)
  target_sources(${KYNEMA_DRIVER_LIB_NAME} PRIVATE
    modules/KynemaFMB.h)
  target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC KynemaFMB::kynema_fmb_library)
  target_compile_definitions(${KYNEMA_DRIVER_LIB_NAME} PUBLIC KYNEMA_DRIVER_ENABLE_FMB)
endif()
if(KYNEMA_DRIVER_ENABLE_SGF)
  target_sources(${KYNEMA_DRIVER_LIB_NAME} PRIVATE modules/KynemaSGF.h)
  target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC Kynema-SGF::kynema_sgf_api Kynema-SGF::buildInfokynema_sgf_obj AMReX::amrex)
  target_compile_definitions(${KYNEMA_DRIVER_LIB_NAME} PUBLIC KYNEMA_DRIVER_ENABLE_SGF)
  # Kynema-SGF classes register themselves with factories at startup. Nothing
  # refers to many of them by name, so the linker drops them from a static
  # library. Link the installed objects in that case. --whole-archive is not an
  # option because Kokkos' nvcc_wrapper moves linker flags away from libraries.
  get_target_property(KYNEMA_SGF_API_TYPE Kynema-SGF::kynema_sgf_api TYPE)
  if(KYNEMA_SGF_API_TYPE STREQUAL "STATIC_LIBRARY")
    get_target_property(KYNEMA_SGF_OBJ_TYPE Kynema-SGF::kynema_sgf_obj TYPE)
    if(KYNEMA_SGF_OBJ_TYPE STREQUAL "OBJECT_LIBRARY")
      target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC
        $<TARGET_OBJECTS:Kynema-SGF::kynema_sgf_obj>)
    else()
      message(WARNING
        "This static Kynema-SGF does not install its objects, so Kynema-SGF cases will fail at startup. Update and reinstall Kynema-SGF.")
    endif()
  endif()
endif()
if(KYNEMA_DRIVER_ENABLE_UGF)
  target_sources(${KYNEMA_DRIVER_LIB_NAME} PRIVATE modules/KynemaUGF.cpp modules/KynemaUGF.h)
  target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC Kynema-UGF::kynema_ugf_lib)
  target_compile_definitions(${KYNEMA_DRIVER_LIB_NAME} PUBLIC KYNEMA_DRIVER_ENABLE_UGF)
endif()

target_include_directories(${KYNEMA_DRIVER_LIB_NAME} PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC yaml-cpp tioga nlohmann_json::nlohmann_json)

# Kynema-SGF classes register themselves with factories at startup. Nothing
# refers to many of them by name, so the linker drops them from a static
# library. Link the installed objects in that case. --whole-archive is not an
# option because Kokkos' nvcc_wrapper moves linker flags away from libraries.
get_target_property(KYNEMA_SGF_API_TYPE Kynema-SGF::kynema_sgf_api TYPE)
if(KYNEMA_SGF_API_TYPE STREQUAL "STATIC_LIBRARY")
  get_target_property(KYNEMA_SGF_OBJ_TYPE Kynema-SGF::kynema_sgf_obj TYPE)
  if(KYNEMA_SGF_OBJ_TYPE STREQUAL "OBJECT_LIBRARY")
    target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC
      $<TARGET_OBJECTS:Kynema-SGF::kynema_sgf_obj>)
  else()
    message(WARNING
      "This static Kynema-SGF does not install its objects, so Kynema-SGF cases will fail at startup. Update and reinstall Kynema-SGF.")
  endif()
endif()

target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC $<$<BOOL:${MPI_CXX_FOUND}>:MPI::MPI_CXX>)
target_link_libraries(${KYNEMA_DRIVER_LIB_NAME} PUBLIC $<$<BOOL:${MPI_Fortran_FOUND}>:MPI::MPI_Fortran>)

# Solve -fallow-argument-mismatch from fortran possibly making its way into arguments passed to clang
#if(CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
#  set(TARGET_FLAGS "")
#  get_target_property(TARGET_FLAGS MPI::MPI_Fortran INTERFACE_COMPILE_OPTIONS)
#  message(STATUS "MPI fortran options are: ${TARGET_FLAGS}")
#  if((NOT "${TARGET_FLAGS}" STREQUAL "") AND (NOT "${TARGET_FLAGS}" STREQUAL "TARGET_FLAGS-NOTFOUND"))
#    message(STATUS "Removing -fallow-argument-mismatch from MPI fortran options if it exists...")
#    string(REPLACE "-fallow-argument-mismatch" "" TARGET_FLAGS ${TARGET_FLAGS})
#    set_target_properties(MPI::MPI_Fortran PROPERTIES INTERFACE_COMPILE_OPTIONS "${TARGET_FLAGS}")
#  endif()
#endif()
