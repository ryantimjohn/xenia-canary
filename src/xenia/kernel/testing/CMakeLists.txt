xe_test_suite(xenia-kernel-tests ${CMAKE_CURRENT_SOURCE_DIR}
  LINKS fmt mspack xenia-base
)

# The LZX decompressor behind the kernel's LDI exports and the Ob layer's
# rules for title-defined object types are host-only code, so the suite
# compiles them in rather than linking the whole kernel.
if(TARGET xenia-kernel-tests)
  target_sources(xenia-kernel-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../xboxkrnl/guest_object_type.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/../xboxkrnl/lzx_decompressor.cc
  )
endif()
