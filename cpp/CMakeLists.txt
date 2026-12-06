cmake_minimum_required(VERSION 3.20)
# 프로젝트 이름 = 파이썬 모듈 이름(vncore). 엔진 라이브러리 대상은 vn(Rust 가 링크), 파이썬 모듈 대상은 vncore.
project(vncore CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(VN_CUDA "NVIDIA GPU(CUDA) 판" OFF)

file(GLOB VN_SOURCES CONFIGURE_DEPENDS src/*.cpp capi/*.cpp)   # capi = C 입구(Rust 등), 같은 정적 라이브러리에
# GPU: 맥 = Metal(셰이더 소스를 실행 중 컴파일하려고 머리 파일로 넣음), 그 밖 = 없음(CPU 판만)
if(APPLE)
  enable_language(OBJCXX)
  # 셰이더 소스 = 같이 쓰는 숫자(gpu_consts.h) + 인자 구조체(gpu_params.h) + kernels*.metal, 이 차례로 이어 붙임
  # (뒤 파일이 앞 파일의 상수·함수를 씀)
  set(VN_KERNEL_PARTS src/gpu/gpu_consts.h src/gpu/gpu_params.h src/gpu/kernels.metal src/gpu/kernels_stack.metal
      src/gpu/kernels_denoise.metal src/gpu/kernels_align.metal src/gpu/kernels_stats.metal src/gpu/kernels_frame.metal
      src/gpu/kernels_reject.metal)
  set(VN_KERNELS "")
  foreach(part ${VN_KERNEL_PARTS})
    file(READ ${part} VN_KERNEL_PART)
    string(APPEND VN_KERNELS "${VN_KERNEL_PART}")
  endforeach()
  file(WRITE ${CMAKE_BINARY_DIR}/gen/kernels_src.h
       "#pragma once\nstatic const char* KERNELS_SRC = R\"VNMTL(${VN_KERNELS})VNMTL\";\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${VN_KERNEL_PARTS})
  set(VN_METAL_SOURCES src/gpu/gpu_metal.mm src/gpu/gpu_metal_align.mm src/gpu/gpu_metal_denoise.mm
      src/gpu/gpu_metal_frame.mm src/gpu/gpu_metal_stack.mm src/gpu/gpu_metal_stats.mm)
  list(APPEND VN_SOURCES ${VN_METAL_SOURCES} src/gpu/gpu_host.cpp)
elseif(VN_CUDA)
  # CUDA 판: 스레드마다 기본 스트림 따로(여러 스레드가 동시에 GPU 함수를 부름), 곱·더하기 안 합침(CPU 판과 가깝게)
  # CUDA 13 이 아는 소비자 세대 전부(RTX 20·GTX 16 ~ RTX 50) + 앞으로 나올 카드용 PTX.
  # enable_language 전에: 안 그러면 컴파일러 기본값(75 하나)으로 정해짐
  if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
    set(CMAKE_CUDA_ARCHITECTURES 75-real 80-real 86-real 89-real 90-real 120-real 120-virtual)
  endif()
  enable_language(CUDA)
  find_package(CUDAToolkit REQUIRED)
  set(CMAKE_CUDA_STANDARD 17)   # .cu 번역 단위만 C++17(호스트 C++ 은 20)
  list(APPEND VN_SOURCES src/gpu/gpu_cuda.cu src/gpu/gpu_cuda_align.cu src/gpu/gpu_cuda_denoise.cu
       src/gpu/gpu_cuda_frame.cu src/gpu/gpu_cuda_stack.cu src/gpu/gpu_cuda_stats.cu src/gpu/gpu_host.cpp)
else()
  list(APPEND VN_SOURCES src/gpu/gpu_none.cpp)
endif()
add_library(vn STATIC ${VN_SOURCES})
# 정답(파이썬) 비교 단계: 결과 비트에 닿는 깃발 — 값을 바꾸지 말 것. -ffast-math 금지(분위수·분기 결과가 바뀜).
# C++ 은 곱·더하기를 따로 반올림(numpy 와 같게, FMA 없음): clang·gcc -ffp-contract=off, MSVC /fp:precise(VS2022 부터 안 합침).
# 최적화 단계는 이것이 정함(기본 Release 깃발 뒤에 붙어 이김). PUBLIC = 같은 머리 파일을 쓰는 파이썬 모듈도 같은 깃발.
# Metal 호스트(.mm, OBJCXX)는 기본 Release 깃발 그대로 둠(-O3, 합치기 허용) — 옮기거나 맞추면 GPU 판 값이 바뀔 수 있음.
if(MSVC)
  target_compile_options(vn PUBLIC $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:/O2;/fp:precise>
                         $<$<COMPILE_LANGUAGE:CXX>:/utf-8;/bigobj>)   # 소스는 UTF-8(한글 주석·문자열)
  target_compile_definitions(vn PUBLIC _USE_MATH_DEFINES NOMINMAX)
else()
  target_compile_options(vn PUBLIC $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:-O2;-ffp-contract=off>)
  target_compile_options(vn PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>)   # 경고만(결과 무관)
endif()
# RAW 현상(사진 묶음 Rust 판): LibRaw 가 있으면(맥 brew install libraw, 윈도우는 libraw.org Win64 판을 푼 폴더 = 환경 변수 LIBRAW_DIR) 씀,
# 없으면 RAW 만 안 됨
find_path(VN_LIBRAW_INC libraw/libraw.h HINTS /opt/homebrew/opt/libraw/include $ENV{LIBRAW_DIR})
find_library(VN_LIBRAW_LIB NAMES raw_r libraw HINTS /opt/homebrew/opt/libraw/lib $ENV{LIBRAW_DIR}/lib)
# JXL 저장(capi/vn_jxl.cpp): libjxl 이 있으면(맥 brew install jpeg-xl, 윈도우 = 환경 변수 LIBJXL_DIR) 앱 안에서, 없으면 cjxl 로
find_path(VN_JXL_INC jxl/encode.h HINTS /opt/homebrew/opt/jpeg-xl/include $ENV{LIBJXL_DIR}/include)
find_library(VN_JXL_LIB NAMES jxl HINTS /opt/homebrew/opt/jpeg-xl/lib $ENV{LIBJXL_DIR}/lib)
find_library(VN_JXL_THREADS_LIB NAMES jxl_threads HINTS /opt/homebrew/opt/jpeg-xl/lib $ENV{LIBJXL_DIR}/lib)
if(VN_JXL_INC AND VN_JXL_LIB AND VN_JXL_THREADS_LIB)
  target_compile_definitions(vn PRIVATE VN_HAS_JXL)
  target_include_directories(vn PRIVATE ${VN_JXL_INC})
  target_link_libraries(vn PUBLIC ${VN_JXL_LIB} ${VN_JXL_THREADS_LIB})
  if(WIN32)   # 윈도우 = 직접 빌드한 정적 라이브러리(/MD, x64-windows-md): 딸린 것까지
    target_compile_definitions(vn PRIVATE JXL_STATIC_DEFINE JXL_THREADS_STATIC_DEFINE JXL_CMS_STATIC_DEFINE)
    foreach(dep jxl_cms hwy brotlienc brotlidec brotlicommon)
      find_library(VN_JXL_DEP_${dep} NAMES ${dep} HINTS $ENV{LIBJXL_DIR}/lib)
      if(VN_JXL_DEP_${dep})
        target_link_libraries(vn PUBLIC ${VN_JXL_DEP_${dep}})
      endif()
    endforeach()
  endif()
endif()
if(VN_LIBRAW_INC AND VN_LIBRAW_LIB)
  target_compile_definitions(vn PRIVATE VN_HAS_LIBRAW)
  target_include_directories(vn PRIVATE ${VN_LIBRAW_INC})
  target_link_libraries(vn PUBLIC ${VN_LIBRAW_LIB})
endif()
target_include_directories(vn PUBLIC src capi PRIVATE ${CMAKE_BINARY_DIR}/gen)
if(APPLE)
  set_source_files_properties(${VN_METAL_SOURCES} PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(vn PUBLIC "-framework Metal" "-framework Foundation")
endif()
if(VN_CUDA AND NOT APPLE)
  # --fmad=false: 곱·더하기 안 합침(CPU 판과 같게, 결과 비트에 닿음 — 바꾸지 말 것), 스레드마다 기본 스트림 따로.
  # 한글 문자열: nvcc 앞단(cudafe)이 UTF-8 로 읽게(안 그러면 윈도우 코드페이지로 읽어 따옴표가 깨짐), 호스트 MSVC 는 /utf-8
  target_compile_options(vn PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:--fmad=false --default-stream per-thread
                         -Xcudafe=--unicode_source_kind=UTF-8>
                         $<$<AND:$<COMPILE_LANGUAGE:CUDA>,$<CXX_COMPILER_ID:MSVC>>:-Xcompiler=/utf-8>)
  target_link_libraries(vn PUBLIC CUDA::cudart_static)
endif()
set_target_properties(vn PROPERTIES POSITION_INDEPENDENT_CODE ON)

# 파이썬 모듈은 PYTHON_EXE 를 줄 때만(Rust 쪽 빌드는 정적 라이브러리 vn 만 씀)
if(PYTHON_EXE)
  execute_process(COMMAND ${PYTHON_EXE} -m pybind11 --cmakedir OUTPUT_VARIABLE pybind11_DIR OUTPUT_STRIP_TRAILING_WHITESPACE
                  RESULT_VARIABLE VN_PYBIND11_RC)
  if(NOT VN_PYBIND11_RC EQUAL 0)
    message(FATAL_ERROR "pybind11 을 못 찾음(${PYTHON_EXE} -m pybind11): pip install pybind11")
  endif()
  set(PYBIND11_FINDPYTHON ON)
  set(Python_EXECUTABLE ${PYTHON_EXE})
  find_package(pybind11 CONFIG REQUIRED)
  pybind11_add_module(vncore NO_EXTRAS python/bind.cpp python/bind_align.cpp python/bind_image.cpp
                      python/bind_render.cpp python/bind_stack.cpp)   # NO_EXTRAS: 심볼 안 지움(프로파일용)
  target_link_libraries(vncore PRIVATE vn)
endif()
