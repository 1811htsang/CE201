# User-customizable firmware sources and include paths.
# Edit these lists to add, remove, or replace optional implementation modules.
# Paths are resolved from the uEDP project root (UEDP_PROJECT_DIR).

set(UEDP_EXTRA_SOURCES
  "${UEDP_PROJECT_DIR}/../../libfft/kiss_fft.c"
  "${UEDP_PROJECT_DIR}/../../libfft/kiss_fftr.c"
  "${UEDP_PROJECT_DIR}/../../libmfcc/Source/mfcc.c"
)

set(UEDP_EXTRA_INCLUDE_DIRS
  "${UEDP_PROJECT_DIR}/../../libfft"
  "${UEDP_PROJECT_DIR}/../../libmfcc/Include"
)

if(PLAT STREQUAL "LINUX")
  list(APPEND UEDP_EXTRA_SOURCES
    "${UEDP_PROJECT_DIR}/sources/pal/arch/linux/specific.c"
    "${UEDP_PROJECT_DIR}/sources/pal/arch/linux/linux_storage.c"
  )
  list(APPEND UEDP_EXTRA_INCLUDE_DIRS
    "${UEDP_PROJECT_DIR}/sources/pal/arch/linux"
  )
endif()

# STM32H723 board support adds the generated FatFs and SD-card driver sources.
if(PLAT STREQUAL "STM32H723")
  list(APPEND UEDP_EXTRA_SOURCES
    "${UEDP_PROJECT_DIR}/sources/pal/arch/stm32h723/stm32h723_storage.c"
    "${UEDP_PROJECT_DIR}/../FATFS/App/fatfs.c"
    "${UEDP_PROJECT_DIR}/../FATFS/Target/bsp_driver_sd.c"
    "${UEDP_PROJECT_DIR}/../FATFS/Target/sd_diskio.c"
    "${UEDP_PROJECT_DIR}/../Middlewares/Third_Party/FatFs/src/diskio.c"
    "${UEDP_PROJECT_DIR}/../Middlewares/Third_Party/FatFs/src/ff.c"
    "${UEDP_PROJECT_DIR}/../Middlewares/Third_Party/FatFs/src/ff_gen_drv.c"
  )

  list(APPEND UEDP_EXTRA_INCLUDE_DIRS
    "${UEDP_PROJECT_DIR}/../FATFS/App"
    "${UEDP_PROJECT_DIR}/../FATFS/Target"
    "${UEDP_PROJECT_DIR}/../Middlewares/Third_Party/FatFs/src"
  )
endif()
