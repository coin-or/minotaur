install(CODE "set(MNTR_LOGO_DIR \"${CMAKE_CURRENT_SOURCE_DIR}\")")
install(CODE [[
  set(f "${MNTR_LOGO_DIR}/logo.txt")
  if (NOT DEFINED ENV{NO_COLOR} AND DEFINED ENV{TERM}
      AND NOT "$ENV{TERM}" STREQUAL "dumb"
      AND EXISTS "${MNTR_LOGO_DIR}/logo_color.txt")
    set(f "${MNTR_LOGO_DIR}/logo_color.txt")
  endif()
  file(READ "${f}" T)
  message("${T}")
]])
