set(srcs main.c nmea.c store.c uplink.c)

if(CONFIG_TRACKER_LINK_WIFI)
    list(APPEND srcs wifi.c)
else()
    list(APPEND srcs lte.c at.c)
endif()

idf_component_register(SRCS ${srcs} INCLUDE_DIRS ".")
