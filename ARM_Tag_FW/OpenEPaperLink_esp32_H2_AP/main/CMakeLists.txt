if(CONFIG_OEPL_USB_SERIAL_JTAG)
    idf_component_register(
        SRC_DIRS "../../OpenEPaperLink_esp32_C6_AP/main"
        INCLUDE_DIRS "../../OpenEPaperLink_esp32_C6_AP/main"
        REQUIRES esp_driver_usb_serial_jtag
    )
else()
    idf_component_register(
        SRC_DIRS "../../OpenEPaperLink_esp32_C6_AP/main"
        INCLUDE_DIRS "../../OpenEPaperLink_esp32_C6_AP/main"
    )
endif()
