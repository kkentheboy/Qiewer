# Execution-only raster codec dependencies, reused offline from pinned OpenCV.
# ImageLoadRuntime/DecodePath remains the sole load/request policy owner.
set(OPENCV_3P "${QIEWER_OPENCV_ROOT}/sources/3rdparty")
set(ZLIB_SRC "${OPENCV_3P}/zlib")
set(TIFF_SRC "${OPENCV_3P}/libtiff")
set(WEBP_SRC "${OPENCV_3P}/libwebp")
if(NOT EXISTS "${TIFF_SRC}/tiffio.h" OR NOT EXISTS "${WEBP_SRC}/src/webp/decode.h")
    message(FATAL_ERROR "Qiewer: pinned OpenCV raster codec sources are missing")
endif()
file(GLOB QIEWER_WEBP_SOURCES CONFIGURE_DEPENDS
    "${WEBP_SRC}/src/dec/*.c" "${WEBP_SRC}/src/dsp/*.c" "${WEBP_SRC}/src/utils/*.c")
add_library(QiewerRasterWebp STATIC ${QIEWER_WEBP_SOURCES})
target_include_directories(QiewerRasterWebp PUBLIC "${WEBP_SRC}" "${WEBP_SRC}/src")
target_compile_definitions(QiewerRasterWebp PRIVATE WEBP_USE_THREAD)
set_property(TARGET QiewerRasterWebp PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(ZLIB_CMAKE_DIR "${CMAKE_CURRENT_BINARY_DIR}/zlib-config")
file(MAKE_DIRECTORY "${ZLIB_CMAKE_DIR}")
set(Z_PREFIX OFF)
set(Z_HAVE_UNISTD_H OFF)
configure_file("${ZLIB_SRC}/zconf.h.cmakein" "${ZLIB_CMAKE_DIR}/zconf.h" @ONLY)

add_library(QiewerRasterZlib STATIC
    "${ZLIB_SRC}/adler32.c"
    "${ZLIB_SRC}/compress.c"
    "${ZLIB_SRC}/crc32.c"
    "${ZLIB_SRC}/deflate.c"
    "${ZLIB_SRC}/gzclose.c"
    "${ZLIB_SRC}/gzlib.c"
    "${ZLIB_SRC}/gzread.c"
    "${ZLIB_SRC}/gzwrite.c"
    "${ZLIB_SRC}/inflate.c"
    "${ZLIB_SRC}/infback.c"
    "${ZLIB_SRC}/inftrees.c"
    "${ZLIB_SRC}/inffast.c"
    "${ZLIB_SRC}/trees.c"
    "${ZLIB_SRC}/uncompr.c"
    "${ZLIB_SRC}/zutil.c")
target_include_directories(QiewerRasterZlib PUBLIC "${ZLIB_SRC}" "${ZLIB_CMAKE_DIR}")
target_compile_definitions(QiewerRasterZlib PRIVATE
    _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS ZLIB_INTERNAL)
set_property(TARGET QiewerRasterZlib PROPERTY MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_property(TARGET QiewerRasterZlib PROPERTY C_STANDARD 99)

# The libtiff CMake file in the OpenCV tree relies on OpenCV helper macros and
# a much larger dependency graph. Keep the optional bounded adapter dependency
# local while using the same pinned implementation; other layouts/codecs retain
# the existing WIC/GDI fallback.
set(TIFF_CFG_DIR "${CMAKE_CURRENT_BINARY_DIR}/tiff-config")
file(MAKE_DIRECTORY "${TIFF_CFG_DIR}")
set(CCITT_SUPPORT 1)
set(CHECK_JPEG_YCBCR_SUBSAMPLING 1)
set(CHUNKY_STRIP_READ_SUPPORT 1)
set(HAVE_ASSERT_H 1)
set(HAVE_FCNTL_H 1)
set(HAVE_IO_H 1)
set(HAVE_LIMITS_H 1)
set(HAVE_MALLOC_H 1)
set(HAVE_MEMORY_H 1)
set(HAVE_STDINT_H 1)
set(HAVE_STRING_H 1)
set(HAVE_SYS_TYPES_H 0)
set(HAVE_SETMODE 1)
set(HAVE_MEMMOVE 1)
set(HAVE_STRCHR 1)
set(HAVE_STRRCHR 1)
set(HAVE_STRSTR 1)
set(HAVE_STRTOL 1)
set(HAVE_STRTOULL 1)
set(HAVE_LZW_SUPPORT 1)
set(LZW_SUPPORT 1)
set(PACKBITS_SUPPORT 1)
set(PACKBITS_SUPPORT 1)
set(THUNDER_SUPPORT 1)
set(NEXT_SUPPORT 1)
set(LOGLUV_SUPPORT 1)
set(MDI_SUPPORT 1)
set(ZLIB_SUPPORT 1)
set(ZIP_SUPPORT 1)
set(STRIP_SIZE_DEFAULT 8192)
set(SUBIFD_SUPPORT 1)
set(DEFAULT_EXTRASAMPLE_AS_ALPHA 1)
set(JPEG_SUPPORT 0)
set(JBIG_SUPPORT 0)
set(LZMA_SUPPORT 0)
set(PIXARLOG_SUPPORT 0)
set(OJPEG_SUPPORT 0)
set(WEBP_SUPPORT 0)
set(ZSTD_SUPPORT 0)
set(USE_WIN32_FILEIO 1)
set(HOST_BIG_ENDIAN 0)
set(HOST_FILLORDER FILLORDER_LSB2MSB)
set(HAVE_IEEEFP 1)
set(SIZEOF_SIZE_T 8)
set(TIFF_INT8_T "signed char")
set(TIFF_UINT8_T "unsigned char")
set(TIFF_INT16_T "signed short")
set(TIFF_UINT16_T "unsigned short")
set(TIFF_INT32_T "signed int")
set(TIFF_UINT32_T "unsigned int")
set(TIFF_INT64_T "signed long long")
set(TIFF_UINT64_T "unsigned long long")
set(TIFF_SSIZE_T "signed long long")
set(TIFF_MAX_DIR_COUNT 1048576)
set(PACKAGE_NAME "qiewer-raster-codecs")
set(PACKAGE_TARNAME "qiewer-raster-codecs")
set(PACKAGE_URL "")
set(PACKAGE_BUGREPORT "")
set(LIBTIFF_MAJOR_VERSION 4)
set(LIBTIFF_MINOR_VERSION 7)
set(LIBTIFF_MICRO_VERSION 1)
set(LIBTIFF_VERSION "4.7.1")
set(LIBTIFF_RELEASE_DATE 20250911)
configure_file("${TIFF_SRC}/tiffconf.h.cmake.in" "${TIFF_CFG_DIR}/tiffconf.h" @ONLY)
configure_file("${TIFF_SRC}/tif_config.h.cmake.in" "${TIFF_CFG_DIR}/tif_config.h" @ONLY)
configure_file("${TIFF_SRC}/tiffvers.h.cmake.in" "${TIFF_CFG_DIR}/tiffvers.h" @ONLY)

set(TIFF_SOURCES
    tif_aux.c tif_close.c tif_codec.c tif_color.c tif_compress.c
    tif_dir.c tif_dirinfo.c tif_dirread.c tif_dirwrite.c tif_dumpmode.c
    tif_error.c tif_extension.c tif_fax3.c tif_fax3sm.c tif_flush.c
    tif_getimage.c tif_hash_set.c tif_jbig.c tif_jpeg_12.c tif_jpeg.c
    tif_luv.c tif_lzma.c tif_lzw.c tif_next.c tif_ojpeg.c tif_open.c
    tif_packbits.c tif_pixarlog.c tif_predict.c tif_print.c tif_read.c
    tif_strip.c tif_swab.c tif_thunder.c tif_tile.c tif_version.c
    tif_warning.c tif_webp.c tif_write.c tif_zip.c tif_zstd.c tif_win32.c)
list(TRANSFORM TIFF_SOURCES PREPEND "${TIFF_SRC}/")
add_library(QiewerRasterTiff STATIC ${TIFF_SOURCES})
target_include_directories(QiewerRasterTiff PUBLIC "${TIFF_SRC}" "${TIFF_CFG_DIR}")
target_include_directories(QiewerRasterTiff PRIVATE "${ZLIB_SRC}" "${ZLIB_CMAKE_DIR}")
target_compile_definitions(QiewerRasterTiff PRIVATE
    _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(QiewerRasterTiff PUBLIC QiewerRasterZlib)
set_property(TARGET QiewerRasterTiff PROPERTY MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_property(TARGET QiewerRasterTiff PROPERTY C_STANDARD 99)
