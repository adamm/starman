idf_component_register(SRCS
                    "ledtest.c"
                    # The game's own driver, so that its signals are what's being tested
                    "../../main/led1642gw.c"
                    INCLUDE_DIRS "." "../../main")
