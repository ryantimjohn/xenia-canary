xe_test_suite(xenia-kernel-tests ${CMAKE_CURRENT_SOURCE_DIR}
  LINKS fmt mspack xenia-base
)

# The LZX decompressor behind the kernel's LDI exports is host-only code, so
# the suite compiles it in rather than linking the whole kernel.
if(TARGET xenia-kernel-tests)
  target_sources(xenia-kernel-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../xboxkrnl/lzx_decompressor.cc
  )
endif()
