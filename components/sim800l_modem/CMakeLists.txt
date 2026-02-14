idf_component_register(
    SRCS "sim800l_modem.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_modem esp_netif driver
)
