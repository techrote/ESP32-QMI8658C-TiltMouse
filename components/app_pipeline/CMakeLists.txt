idf_component_register(
    SRCS "app_pipeline.c" "app_profiles.c"
    INCLUDE_DIRS "include"
    REQUIRES orientation mouse_motion touch_buttons mouse_report touch_input
)
