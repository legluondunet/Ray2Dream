#include <SDL3/SDL.h>
#include "dream/render/vk/window.h"
#include <cassert>
#include <cstdio>
using namespace dream::render;
int main(){
 SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
 assert(SDL_Init(SDL_INIT_GAMEPAD));
 SDL_VirtualJoystickDesc d{}; SDL_INIT_INTERFACE(&d);
 d.type=SDL_JOYSTICK_TYPE_GAMEPAD; d.nbuttons=15;d.naxes=6;d.button_mask=(1u<<15)-1;d.axis_mask=63;d.name="Ray2Dream virtual pad";
 auto id=SDL_AttachVirtualJoystick(&d); assert(id);auto* j=SDL_OpenJoystick(id);assert(j);
 {
 dream::render::vk::Window w;w.set_bindings(Bindings::defaults());w.poll();assert(w.gamepad_connected());
 auto press=[&](SDL_GamepadButton b,bool on){assert(SDL_SetJoystickVirtualButton(j,b,on));SDL_UpdateJoysticks();w.poll();};
 const SDL_GamepadButton btns[]={SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
 const PadControl stick[]={PadControl::StickUp,PadControl::StickDown,PadControl::StickLeft,PadControl::StickRight};
 const PadControl dc[]={PadControl::Up,PadControl::Down,PadControl::Left,PadControl::Right};
 for(int i=0;i<4;i++){press(btns[i],true); assert(w.pad_value(stick[i])==1.f);for(auto c:dc)assert(!w.pad_held(c));assert(!w.held(dream::render::vk::Control::Menu));press(btns[i],false);assert(!w.pad_held(stick[i]));std::printf("physical D-pad %d: movement only PASS\n",i);}
 press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);assert(w.pad_held(PadControl::Up));assert(!w.pad_held(PadControl::StickUp));press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);puts("RB: Knowledge only PASS");
 press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);assert(w.pad_held(PadControl::Down));assert(!w.pad_held(PadControl::StickDown));press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);puts("LB: Murfy only PASS");
 press(SDL_GAMEPAD_BUTTON_BACK,true);assert(w.pressed(dream::render::vk::Control::Menu));press(SDL_GAMEPAD_BUTTON_BACK,false);puts("Select: bindings menu PASS");
 assert(SDL_SetJoystickVirtualAxis(j,SDL_GAMEPAD_AXIS_LEFTY,-32768));SDL_UpdateJoysticks();w.poll();assert(w.pad_value(PadControl::StickUp)==1.f);assert(!w.pad_held(PadControl::Up));puts("Left stick: movement only PASS");
 }
 SDL_CloseJoystick(j);SDL_DetachVirtualJoystick(id);SDL_Quit();
}
