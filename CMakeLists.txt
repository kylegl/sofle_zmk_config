if(CONFIG_SOFLE_USB_COMMAND)
  target_sources(app PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/usb_command.c
    ${CMAKE_CURRENT_LIST_DIR}/src/usb_command_protocol.c)
endif()
