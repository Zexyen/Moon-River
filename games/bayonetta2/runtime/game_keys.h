/* Moon River's default keyboard and mouse layout, made for Bayonetta 2's Type A (nnpad_sdl.c: the order of the keys).
 * X = left mouse, A = right mouse or Enter, B = Space or Backspace, Y = E, ZL = F, L = R, ZR = left Shift,
 * R = Q or mouse 4, STICK_R = middle mouse or V, STICK_L = C, D-pad = the arrows or 1 2 3 and T (taunt),
 * Minus = Tab, Plus = Esc, left stick = W A S D (walk: left Ctrl), right stick = I J K L and the mouse */
#define GAME_KB_KEYS { \
    KB2(VK_RBUTTON, VK_RETURN), KB2(VK_SPACE, VK_BACK), VK_LBUTTON, 'E', 'C', KB2(VK_MBUTTON, 'V'), \
    'R', KB2('Q', VK_XBUTTON1), 'F', VK_LSHIFT, VK_ESCAPE, VK_TAB, KB2(VK_LEFT, '1'), KB2(VK_UP, '2'), KB2(VK_RIGHT, '3'), KB2(VK_DOWN, 'T'), \
    'A', 'W', 'D', 'S', 'J', 'I', 'L', 'K', VK_LCONTROL \
}
/* its text, up to the mouse_camera line */
#define GAME_KB_TEXT \
"; Two keys for one button: separated by a comma (A = MOUSE2, ENTER). Pad and keyboard work at the same time (no switch needed).\r\n" \
"; punch\r\n" \
"X = MOUSE1\r\n" \
"; kick; confirm in menus\r\n" \
"A = MOUSE2, ENTER\r\n" \
"; jump; back in menus\r\n" \
"B = SPACE, BACKSPACE\r\n" \
"; shoot (hold)\r\n" \
"Y = E\r\n" \
"; dodge\r\n" \
"ZR = LSHIFT\r\n" \
"; lock-on\r\n" \
"ZL = F\r\n" \
"; Umbran Climax\r\n" \
"L = R\r\n" \
"; weapon set\r\n" \
"R = Q, MOUSE4\r\n" \
"; reset camera\r\n" \
"STICK_R = MOUSE3, V\r\n" \
"; left stick press\r\n" \
"STICK_L = C\r\n" \
"; pause (also lets the mouse go)\r\n" \
"PLUS = ESC\r\n" \
"; subscreen\r\n" \
"MINUS = TAB\r\n" \
"; D-pad: items / taunt; moves in menus\r\n" \
"LEFT = LEFT, 1\r\nUP = UP, 2\r\nRIGHT = RIGHT, 3\r\nDOWN = DOWN, T\r\n" \
"; Left stick (moving; the menus too). A diagonal is as long as a straight push; WALK held = 0.4 of the travel (walking).\r\n" \
"LSTICK_LEFT = A\r\nLSTICK_UP = W\r\nLSTICK_RIGHT = D\r\nLSTICK_DOWN = S\r\nWALK = LCTRL\r\n" \
"; Right stick (the camera) from keys; the mouse moves it too\r\n" \
"RSTICK_LEFT = J\r\nRSTICK_UP = I\r\nRSTICK_RIGHT = L\r\nRSTICK_DOWN = K\r\n" \
"; The mouse moves the camera (the right stick) once you click into the game (borderless / fullscreen: at once): the cursor\r\n" \
"; is hidden and kept in the window (the capturing click is not passed to the game); Esc (pause) or Alt+Tab lets it go.\r\n" \
"; mouse_camera: on = the mouse turns the camera itself, as far as it moves; stick = the mouse is the right stick (the camera's\r\n" \
"; dead zone and top speed apply); off. Where the game has no free camera, on is the right stick too.\r\n" \
"; mouse_sensitivity: 1.0 = about 0.06 degrees a count (as the stick: full stick at 1200 counts a second); mouse_invert_y = on:\r\n" \
"; mouse up = camera down.\r\n"
