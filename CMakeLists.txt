if(CONFIG_INPUT_IQS9151)
  execute_process(
    COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/scripts/check_electrode_properties.py
            ${ZEPHYR_BASE}/scripts/dts/python-devicetree/src ${ZEPHYR_DTS}
    RESULT_VARIABLE iqs9151_property_check
  )
  if(NOT iqs9151_property_check EQUAL 0)
    message(FATAL_ERROR "Invalid IQS9151 electrode properties; see diagnostic above")
  endif()
endif()

zephyr_include_directories(include)

add_subdirectory(drivers)

if(EXISTS "${APPLICATION_SOURCE_DIR}/include/drivers/behavior.h")
  add_subdirectory(behaviors)
endif()

if(EXISTS "${APPLICATION_SOURCE_DIR}/include/drivers/input_processor.h")
  add_subdirectory(input_processors)
endif()
