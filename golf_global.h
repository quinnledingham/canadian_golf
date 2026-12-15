global Game_Memory game_memory = {};
global SDL_Context sdl_ctx = {};
global Vk_Context vk_ctx = {};
global App_Input app_input = {};
global cui_ctx *ui_ctx = NULL; // CUI, once it is up; input goes to it
global int exit_code = 0;

// palette
global const Color_RGBA golf_table_surround = HexToRGBA(0x2D1D10FF);
global const Color_RGBA golf_felt_green   = HexToRGBA(0x274D14FF);
global const Color_RGBA golf_green        = HexToRGBA(0x005F19FF);
global const Color_RGBA golf_light_green  = HexToRGBA(0x008723FF);
global const Color_RGBA golf_yellow       = HexToRGBA(0xE7D524FF);
global const Color_RGBA golf_light_yellow = HexToRGBA(0xF0E576FF);
global const Color_RGBA golf_dark_yellow  = HexToRGBA(0xC5B416FF);
