#include <SDL3/SDL.h>
#include "dream/render/vk/window.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <cmath>
using namespace dream::render;
using dream::render::vk::Window;
struct Pad { SDL_JoystickID id; SDL_Joystick* j; };
Pad make(const char* name, unsigned vid, unsigned pid, bool sony) {
 SDL_VirtualJoystickDesc d{}; SDL_INIT_INTERFACE(&d);
 d.type=SDL_JOYSTICK_TYPE_GAMEPAD; d.nbuttons=15;d.naxes=6;d.button_mask=(1u<<15)-1;d.axis_mask=63;d.name=name;d.vendor_id=vid;d.product_id=pid;
 auto id=SDL_AttachVirtualJoystick(&d); assert(id);auto* j=SDL_OpenJoystick(id);assert(j);
 if(sony){ char guid[33];SDL_GUIDToString(SDL_GetJoystickGUID(j),guid,sizeof guid);
 std::string mapping=std::string(guid)+",Virtual DS4,a:b1,b:b2,x:b0,y:b3,back:b4,guide:b5,start:b6,leftstick:b7,rightstick:b8,leftshoulder:b9,rightshoulder:b10,dpup:b11,dpdown:b12,dpleft:b13,dpright:b14,leftx:a0,lefty:a1,rightx:a2,righty:a5,lefttrigger:a3,righttrigger:a4,type:ps4,";
 assert(SDL_SetGamepadMapping(id,mapping.c_str())); }
 assert(SDL_SetJoystickVirtualAxis(j,sony?3:4,-32768)); assert(SDL_SetJoystickVirtualAxis(j,sony?4:5,-32768));SDL_UpdateJoysticks();return {id,j};
}
int main(){SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");assert(SDL_Init(SDL_INIT_GAMEPAD)); auto x=make("Virtual Xbox 360",0x045e,0x028e,false);auto p=make("Virtual DS4",0x054c,0x09cc,true);
 {Window w;w.set_bindings(Bindings::defaults());w.poll();assert(w.gamepad_connected());
 auto btn=[&](Pad d,int b,bool v){assert(SDL_SetJoystickVirtualButton(d.j,b,v));SDL_UpdateJoysticks();w.poll();};
 auto ax=[&](Pad d,int a,int v){assert(SDL_SetJoystickVirtualAxis(d.j,a,v));SDL_UpdateJoysticks();w.poll();};
 // DS4 uses different raw button/axis indices from Xbox, yet sees identical logical actions.
 btn(x,0,true);assert(w.pad_held(PadControl::A));assert(!w.pad_held(PadControl::X));btn(x,0,false);
 btn(p,1,true);assert(w.pad_held(PadControl::A));assert(!w.pad_held(PadControl::B));btn(p,1,false);puts("Cross / A: same guest action PASS");
 ax(p,3,32767);assert(w.pad_value(PadControl::LeftTrigger)==1.f);assert(w.pad_value(PadControl::RightTrigger)==0.f);ax(p,3,-32768);assert(w.pad_value(PadControl::LeftTrigger)==0.f);
 ax(x,4,32767);assert(w.pad_value(PadControl::LeftTrigger)==1.f);ax(x,4,-32768);assert(w.pad_value(PadControl::LeftTrigger)==0.f);puts("L2 / LT: same full travel and release PASS");
 ax(p,4,32767);assert(w.pad_value(PadControl::RightTrigger)==1.f);assert(!w.pad_held(PadControl::LeftTrigger));ax(p,4,-32768);puts("R2: independent of L2 PASS");
 ax(x,1,32767);assert(w.pad_value(PadControl::StickDown)==1.f);
 ax(p,1,-32768);assert(w.pad_value(PadControl::StickUp)==1.f);assert(!w.pad_held(PadControl::StickDown));puts("Opposite sticks: only active pad drives movement PASS");
 ax(x,1,30000);assert(w.pad_value(PadControl::StickUp)==1.f);assert(!w.pad_held(PadControl::StickDown));puts("Inactive held stick cannot take over PASS");
 ax(x,1,0);ax(x,1,32767);assert(w.pad_value(PadControl::StickDown)==1.f);assert(!w.pad_held(PadControl::StickUp));puts("Fresh movement switches active pad PASS");
 ax(p,3,32767);assert(w.pad_value(PadControl::LeftTrigger)==1.f);assert(!w.pad_held(PadControl::StickDown));assert(w.pad_value(PadControl::StickUp)==1.f);btn(p,1,true);assert(w.pad_held(PadControl::A));assert(w.pad_value(PadControl::LeftTrigger)==1.f);puts("DS4 combined swim controls PASS");
 ax(p,3,-32768);ax(p,1,0);btn(p,1,false);btn(p,11,true);assert(w.pad_value(PadControl::StickUp)==1.f);assert(!w.pad_held(PadControl::Up));btn(p,11,false);btn(p,10,true);assert(w.pad_held(PadControl::Up));assert(!w.pad_held(PadControl::StickUp));btn(p,10,false);puts("DS4 D-pad / Knowledge separation PASS");
 SDL_CloseJoystick(p.j);SDL_DetachVirtualJoystick(p.id);w.poll();assert(w.pad_value(PadControl::StickDown)==1.f);puts("Unplug active pad: remaining pad restored PASS");
 }
 SDL_CloseJoystick(x.j);SDL_DetachVirtualJoystick(x.id);SDL_Quit();}
