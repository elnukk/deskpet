idf_component_register(
    SRCS
        main.cpp
        llm.cpp
        dot_q4_pie.S
        ui.cpp
        model_data.cpp
        tok_data.cpp
        hal_m5.cpp
        pet/events.cpp
        pet/json.cpp
        pet/pack.cpp
        pet/mood.cpp
        keyboard/Keyboard.cpp
        keyboard/KeyboardReader/IOMatrix.cpp
        keyboard/KeyboardReader/TCA8418.cpp
        keyboard/Adafruit_TCA8418/Adafruit_TCA8418.cpp
    INCLUDE_DIRS .
    # The behavior pack (the pet's personality), readable as
    # _binary_pack_json_start/_end. Edit it, or point this at your own pack.json.
    EMBED_TXTFILES ../packs/newborn/pack.json
    PRIV_REQUIRES esp_timer driver
)
