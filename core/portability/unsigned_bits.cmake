# SPDX-License-Identifier: Apache-2.0
# The reference macros shift signed int values, including full-width fields.
# Perform those bit operations in exactly 32 unsigned bits in generated copies.
function(etcpack_unsigned_bits source_variable)
  set(source "${${source_variable}}")
  set(names MASK PUTBITS MASKHIGH PUTBITSHIGH GETBITS GETBITSHIGH)
  set(replacements
    "#define MASK(size, startpos) (((size) == 0 ? std::uint32_t(0) : (std::uint32_t(0xffffffff) >> (32-(size)))) << SHIFT(size,startpos))"
    "#define PUTBITS(dest, data, size, startpos) dest = ((std::uint32_t(dest) & ~MASK(size, startpos)) | ((std::uint32_t(data) << SHIFT(size, startpos)) & MASK(size,startpos)))"
    "#define MASKHIGH(size, startpos) (((size) == 0 ? std::uint32_t(0) : (std::uint32_t(0xffffffff) >> (32-(size)))) << SHIFTHIGH(size,startpos))"
    "#define PUTBITSHIGH(dest, data, size, startpos) dest = ((std::uint32_t(dest) & ~MASKHIGH(size, startpos)) | ((std::uint32_t(data) << SHIFTHIGH(size, startpos)) & MASKHIGH(size,startpos)))"
    "#define GETBITS(source, size, startpos) ((std::uint32_t(source) >> SHIFT(size,startpos)) & ((size) == 0 ? std::uint32_t(0) : (std::uint32_t(0xffffffff) >> (32-(size)))))"
    "#define GETBITSHIGH(source, size, startpos) ((std::uint32_t(source) >> SHIFTHIGH(size,startpos)) & ((size) == 0 ? std::uint32_t(0) : (std::uint32_t(0xffffffff) >> (32-(size)))))")
  foreach(index RANGE 0 5)
    list(GET names ${index} name)
    list(GET replacements ${index} replacement)
    set(pattern "#define ${name}\\([^\n]*")
    string(REGEX MATCHALL "${pattern}" matches "${source}")
    list(LENGTH matches count)
    if(NOT count EQUAL 1)
      message(FATAL_ERROR "Expected one ${name} definition, found ${count}")
    endif()
    string(REGEX REPLACE "${pattern}" "${replacement}" source "${source}")
  endforeach()
  set(${source_variable} "#include <cstdint>\n${source}" PARENT_SCOPE)
endfunction()
