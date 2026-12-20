/*
===========================================================================
Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company.

This file is part of Spearmint Source Code.

Spearmint Source Code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 3 of the License,
or (at your option) any later version.

Spearmint Source Code is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Spearmint Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, Spearmint Source Code is also subject to certain additional terms.
You should have received a copy of these additional terms immediately following
the terms and conditions of the GNU General Public License.  If not, please
request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional
terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc.,
Suite 120, Rockville, Maryland 20850 USA.
===========================================================================
*/

#ifdef USE_LOCAL_HEADERS
#	include "SDL.h"
#else
#	include <SDL.h>
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "../client/client.h"
#include "../sys/sys_local.h"

#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#endif

#ifdef MACOS_X
// Mouse acceleration needs to be disabled
#define MACOS_X_ACCELERATION_HACK
// Cursor needs hack to hide
#define MACOS_X_CURSOR_HACK
#endif

#ifdef MACOS_X_ACCELERATION_HACK
#include <IOKit/IOTypes.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDParameter.h>
#include <IOKit/hidsystem/event_status_driver.h>
#endif

static cvar_t *in_keyboardDebug     = NULL;

static SDL_Joystick *stick[MAX_SPLITVIEW];
static qboolean stickPlayStationLayout[MAX_SPLITVIEW];
static qboolean in_sdlGameControllerMode;

#define IN_JOYSTICK_RESCAN_INTERVAL 2000
static int joystickRescanTime = 0;

static qboolean mouseAvailable = qfalse;
static qboolean mouseActive = qfalse;
static qboolean keyRepeatEnabled = qfalse;

static cvar_t *in_mouse             = NULL;
#ifdef MACOS_X_ACCELERATION_HACK
static cvar_t *in_disablemacosxmouseaccel = NULL;
static double originalMouseSpeed = -1.0;
#endif
static cvar_t *in_nograb;

static cvar_t *in_joystick[MAX_SPLITVIEW] 			;
static cvar_t *in_joystickDebug[MAX_SPLITVIEW]		;
static cvar_t *in_joystickThreshold[MAX_SPLITVIEW]	;
static cvar_t *in_joystickNo[MAX_SPLITVIEW]			;
static cvar_t *in_joystickUseAnalog[MAX_SPLITVIEW]	;
static cvar_t *in_joystickSaturation[MAX_SPLITVIEW];
static cvar_t *in_joystickCenter[MAX_SPLITVIEW][4];

#define IN_JOYSTICK_CALIBRATION_TIME 2000
static struct {
	qboolean active;
	int endTime;
	int samples;
	double sum[4];
	int minimum[4];
	int maximum[4];
} in_calibration[MAX_SPLITVIEW];
static qboolean in_calibrationCommandRegistered;

#ifdef _WIN32
#define IN_XINPUT_DEVICES 4
static HMODULE in_xinputModule;
static DWORD (WINAPI *in_XInputGetState)( DWORD, XINPUT_STATE * );
static qboolean in_xinputMode;
static qboolean in_xinputConnected[IN_XINPUT_DEVICES];
static int in_xinputDeviceMap[IN_XINPUT_DEVICES];
static int in_xinputDevice[CL_MAX_SPLITVIEW];
static XINPUT_STATE in_xinputState[CL_MAX_SPLITVIEW];
#endif

static int vidRestartTime = 0;

#define CTRL(a) ((a)-'a'+1)

/*
===============
IN_PrintKey
===============
*/
static void IN_PrintKey( const SDL_keysym *keysym, keyNum_t key, qboolean down )
{
	if( down )
		Com_Printf( "+ " );
	else
		Com_Printf( "  " );

	Com_Printf( "0x%02x \"%s\"", keysym->scancode,
			SDL_GetKeyName( keysym->sym ) );

	if( keysym->mod & KMOD_LSHIFT )   Com_Printf( " KMOD_LSHIFT" );
	if( keysym->mod & KMOD_RSHIFT )   Com_Printf( " KMOD_RSHIFT" );
	if( keysym->mod & KMOD_LCTRL )    Com_Printf( " KMOD_LCTRL" );
	if( keysym->mod & KMOD_RCTRL )    Com_Printf( " KMOD_RCTRL" );
	if( keysym->mod & KMOD_LALT )     Com_Printf( " KMOD_LALT" );
	if( keysym->mod & KMOD_RALT )     Com_Printf( " KMOD_RALT" );
	if( keysym->mod & KMOD_LMETA )    Com_Printf( " KMOD_LMETA" );
	if( keysym->mod & KMOD_RMETA )    Com_Printf( " KMOD_RMETA" );
	if( keysym->mod & KMOD_NUM )      Com_Printf( " KMOD_NUM" );
	if( keysym->mod & KMOD_CAPS )     Com_Printf( " KMOD_CAPS" );
	if( keysym->mod & KMOD_MODE )     Com_Printf( " KMOD_MODE" );
	if( keysym->mod & KMOD_RESERVED ) Com_Printf( " KMOD_RESERVED" );

	Com_Printf( " Q:0x%02x(%s)", key, Key_KeynumToString( key ) );

	if( keysym->unicode )
	{
		Com_Printf( " U:0x%02x", keysym->unicode );

		if( keysym->unicode > ' ' && keysym->unicode < '~' )
			Com_Printf( "(%c)", (char)keysym->unicode );
	}

	Com_Printf( "\n" );
}

#define MAX_CONSOLE_KEYS 16

/*
===============
IN_IsConsoleKey
===============
*/
static qboolean IN_IsConsoleKey( keyNum_t key, const unsigned char character )
{
	typedef struct consoleKey_s
	{
		enum
		{
			KEY,
			CHARACTER
		} type;

		union
		{
			keyNum_t key;
			unsigned char character;
		} u;
	} consoleKey_t;

	static consoleKey_t consoleKeys[ MAX_CONSOLE_KEYS ];
	static int numConsoleKeys = 0;
	int i;

	// Only parse the variable when it changes
	if( cl_consoleKeys->modified )
	{
		char *text_p, *token;

		cl_consoleKeys->modified = qfalse;
		text_p = cl_consoleKeys->string;
		numConsoleKeys = 0;

		while( numConsoleKeys < MAX_CONSOLE_KEYS )
		{
			consoleKey_t *c = &consoleKeys[ numConsoleKeys ];
			int charCode = 0;

			token = COM_Parse( &text_p );
			if( !token[ 0 ] )
				break;

			if( strlen( token ) == 4 )
				charCode = Com_HexStrToInt( token );

			if( charCode > 0 )
			{
				c->type = CHARACTER;
				c->u.character = (unsigned char)charCode;
			}
			else
			{
				c->type = KEY;
				c->u.key = Key_StringToKeynum( token );

				// 0 isn't a key
				if( c->u.key <= 0 )
					continue;
			}

			numConsoleKeys++;
		}
	}

	// If the character is the same as the key, prefer the character
	if( key == character )
		key = 0;

	for( i = 0; i < numConsoleKeys; i++ )
	{
		consoleKey_t *c = &consoleKeys[ i ];

		switch( c->type )
		{
			case KEY:
				if( key && c->u.key == key )
					return qtrue;
				break;

			case CHARACTER:
				if( c->u.character == character )
					return qtrue;
				break;
		}
	}

	return qfalse;
}

/*
===============
IN_TranslateSDLToQ3Key
===============
*/
static const char *IN_TranslateSDLToQ3Key( SDL_keysym *keysym,
	keyNum_t *key, qboolean down )
{
	static unsigned char buf[ 2 ] = { '\0', '\0' };

	*buf = '\0';
	*key = 0;

	if( keysym->sym >= SDLK_SPACE && keysym->sym < SDLK_DELETE )
	{
		// These happen to match the ASCII chars
		*key = (int)keysym->sym;
	}
	else
	{
		switch( keysym->sym )
		{
			case SDLK_PAGEUP:       *key = K_PGUP;          break;
			case SDLK_KP9:          *key = K_KP_PGUP;       break;
			case SDLK_PAGEDOWN:     *key = K_PGDN;          break;
			case SDLK_KP3:          *key = K_KP_PGDN;       break;
			case SDLK_KP7:          *key = K_KP_HOME;       break;
			case SDLK_HOME:         *key = K_HOME;          break;
			case SDLK_KP1:          *key = K_KP_END;        break;
			case SDLK_END:          *key = K_END;           break;
			case SDLK_KP4:          *key = K_KP_LEFTARROW;  break;
			case SDLK_LEFT:         *key = K_LEFTARROW;     break;
			case SDLK_KP6:          *key = K_KP_RIGHTARROW; break;
			case SDLK_RIGHT:        *key = K_RIGHTARROW;    break;
			case SDLK_KP2:          *key = K_KP_DOWNARROW;  break;
			case SDLK_DOWN:         *key = K_DOWNARROW;     break;
			case SDLK_KP8:          *key = K_KP_UPARROW;    break;
			case SDLK_UP:           *key = K_UPARROW;       break;
			case SDLK_ESCAPE:       *key = K_ESCAPE;        break;
			case SDLK_KP_ENTER:     *key = K_KP_ENTER;      break;
			case SDLK_RETURN:       *key = K_ENTER;         break;
			case SDLK_TAB:          *key = K_TAB;           break;
			case SDLK_F1:           *key = K_F1;            break;
			case SDLK_F2:           *key = K_F2;            break;
			case SDLK_F3:           *key = K_F3;            break;
			case SDLK_F4:           *key = K_F4;            break;
			case SDLK_F5:           *key = K_F5;            break;
			case SDLK_F6:           *key = K_F6;            break;
			case SDLK_F7:           *key = K_F7;            break;
			case SDLK_F8:           *key = K_F8;            break;
			case SDLK_F9:           *key = K_F9;            break;
			case SDLK_F10:          *key = K_F10;           break;
			case SDLK_F11:          *key = K_F11;           break;
			case SDLK_F12:          *key = K_F12;           break;
			case SDLK_F13:          *key = K_F13;           break;
			case SDLK_F14:          *key = K_F14;           break;
			case SDLK_F15:          *key = K_F15;           break;

			case SDLK_BACKSPACE:    *key = K_BACKSPACE;     break;
			case SDLK_KP_PERIOD:    *key = K_KP_DEL;        break;
			case SDLK_DELETE:       *key = K_DEL;           break;
			case SDLK_PAUSE:        *key = K_PAUSE;         break;

			case SDLK_LSHIFT:
			case SDLK_RSHIFT:       *key = K_SHIFT;         break;

			case SDLK_LCTRL:
			case SDLK_RCTRL:        *key = K_CTRL;          break;

			case SDLK_RMETA:
			case SDLK_LMETA:        *key = K_COMMAND;       break;

			case SDLK_RALT:
			case SDLK_LALT:         *key = K_ALT;           break;

			case SDLK_LSUPER:
			case SDLK_RSUPER:       *key = K_SUPER;         break;

			case SDLK_KP5:          *key = K_KP_5;          break;
			case SDLK_INSERT:       *key = K_INS;           break;
			case SDLK_KP0:          *key = K_KP_INS;        break;
			case SDLK_KP_MULTIPLY:  *key = K_KP_STAR;       break;
			case SDLK_KP_PLUS:      *key = K_KP_PLUS;       break;
			case SDLK_KP_MINUS:     *key = K_KP_MINUS;      break;
			case SDLK_KP_DIVIDE:    *key = K_KP_SLASH;      break;

			case SDLK_MODE:         *key = K_MODE;          break;
			case SDLK_COMPOSE:      *key = K_COMPOSE;       break;
			case SDLK_HELP:         *key = K_HELP;          break;
			case SDLK_PRINT:        *key = K_PRINT;         break;
			case SDLK_SYSREQ:       *key = K_SYSREQ;        break;
			case SDLK_BREAK:        *key = K_BREAK;         break;
			case SDLK_MENU:         *key = K_MENU;          break;
			case SDLK_POWER:        *key = K_POWER;         break;
			case SDLK_EURO:         *key = K_EURO;          break;
			case SDLK_UNDO:         *key = K_UNDO;          break;
			case SDLK_SCROLLOCK:    *key = K_SCROLLOCK;     break;
			case SDLK_NUMLOCK:      *key = K_KP_NUMLOCK;    break;
			case SDLK_CAPSLOCK:     *key = K_CAPSLOCK;      break;

			default:
				if( keysym->sym >= SDLK_WORLD_0 && keysym->sym <= SDLK_WORLD_95 )
					*key = ( keysym->sym - SDLK_WORLD_0 ) + K_WORLD_0;
				break;
		}
	}

	if( down && keysym->unicode && !( keysym->unicode & 0xFF00 ) )
	{
		unsigned char ch = (unsigned char)keysym->unicode & 0xFF;

		switch( ch )
		{
			case 127: // ASCII delete
				if( *key != K_DEL )
				{
					// ctrl-h
					*buf = CTRL('h');
					break;
				}
				// fallthrough

			default: *buf = ch; break;
		}
	}

	if( in_keyboardDebug->integer )
		IN_PrintKey( keysym, *key, down );

	// Keys that have ASCII names but produce no character are probably
	// dead keys -- ignore them
	if( down && strlen( Key_KeynumToString( *key ) ) == 1 &&
		keysym->unicode == 0 )
	{
		if( in_keyboardDebug->integer )
			Com_Printf( "  Ignored dead key '%c'\n", *key );

		*key = 0;
	}

	if( IN_IsConsoleKey( *key, *buf ) )
	{
		// Console keys can't be bound or generate characters
		*key = K_CONSOLE;
		*buf = '\0';
	}

	// Don't allow extended ASCII to generate characters
	if( *buf & 0x80 )
		*buf = '\0';

	return (char *)buf;
}

#ifdef MACOS_X_ACCELERATION_HACK
/*
===============
IN_GetIOHandle
===============
*/
static io_connect_t IN_GetIOHandle(void) // mac os x mouse accel hack
{
	io_connect_t iohandle = MACH_PORT_NULL;
	kern_return_t status;
	io_service_t iohidsystem = MACH_PORT_NULL;
	mach_port_t masterport;

	status = IOMasterPort(MACH_PORT_NULL, &masterport);
	if(status != KERN_SUCCESS)
		return 0;

	iohidsystem = IORegistryEntryFromPath(masterport, kIOServicePlane ":/IOResources/IOHIDSystem");
	if(!iohidsystem)
		return 0;

	status = IOServiceOpen(iohidsystem, mach_task_self(), kIOHIDParamConnectType, &iohandle);
	IOObjectRelease(iohidsystem);

	return iohandle;
}
#endif

/*
===============
IN_GobbleMotionEvents
===============
*/
static void IN_GobbleMotionEvents( void )
{
	SDL_Event dummy[ 1 ];

	// Gobble any mouse motion events
	SDL_PumpEvents( );
	while( SDL_PeepEvents( dummy, 1, SDL_GETEVENT,
		SDL_EVENTMASK( SDL_MOUSEMOTION ) ) ) { }
}

/*
===============
IN_GetUIMousePosition
===============
*/
static void IN_GetUIMousePosition( int localClientNum, int *x, int *y )
{
	if( uivm )
	{
		int pos = VM_Call( uivm, UI_MOUSE_POSITION, localClientNum );
		*x = Com_Clamp(0, cls.glconfig.vidWidth - 1, pos & 0xFFFF);
		*y = Com_Clamp(0, cls.glconfig.vidHeight - 1, ( pos >> 16 ) & 0xFFFF);
	}
	else
	{
		*x = cls.glconfig.vidWidth / 2;
		*y = cls.glconfig.vidHeight / 2;
	}
}

/*
===============
IN_SetUIMousePosition
===============
*/
static void IN_SetUIMousePosition( int localClientNum, int x, int y )
{
	if( uivm )
	{
		VM_Call( uivm, UI_SET_MOUSE_POSITION, localClientNum, x, y );
	}
}

/*
===============
IN_ActivateMouse
===============
*/
static void IN_ActivateMouse( void )
{
	if (!mouseAvailable || !SDL_WasInit( SDL_INIT_VIDEO ) )
		return;

#ifdef MACOS_X_ACCELERATION_HACK
	if (!mouseActive) // mac os x mouse accel hack
	{
		// Save the status of mouse acceleration
		originalMouseSpeed = -1.0; // in case of error
		if(in_disablemacosxmouseaccel->integer)
		{
			io_connect_t mouseDev = IN_GetIOHandle();
			if(mouseDev != 0)
			{
				if(IOHIDGetAccelerationWithKey(mouseDev, CFSTR(kIOHIDMouseAccelerationType), &originalMouseSpeed) == kIOReturnSuccess)
				{
					Com_Printf("previous mouse acceleration: %f\n", originalMouseSpeed);
					if(IOHIDSetAccelerationWithKey(mouseDev, CFSTR(kIOHIDMouseAccelerationType), -1.0) != kIOReturnSuccess)
					{
						Com_Printf("Could not disable mouse acceleration (failed at IOHIDSetAccelerationWithKey).\n");
						Cvar_Set ("in_disablemacosxmouseaccel", 0);
					}
				}
				else
				{
					Com_Printf("Could not disable mouse acceleration (failed at IOHIDGetAccelerationWithKey).\n");
					Cvar_Set ("in_disablemacosxmouseaccel", 0);
				}
				IOServiceClose(mouseDev);
			}
			else
			{
				Com_Printf("Could not disable mouse acceleration (failed at IO_GetIOHandle).\n");
				Cvar_Set ("in_disablemacosxmouseaccel", 0);
			}
		}
	}
#endif

	if( !mouseActive )
	{
		SDL_ShowCursor( 0 );
#ifdef MACOS_X_CURSOR_HACK
		// This is a bug in the current SDL/macosx...have to toggle it a few
		//  times to get the cursor to hide.
		SDL_ShowCursor( 1 );
		SDL_ShowCursor( 0 );
#endif
		SDL_WM_GrabInput( SDL_GRAB_ON );

		IN_GobbleMotionEvents( );
	}

	// in_nograb makes no sense in fullscreen mode
	if( !Cvar_VariableIntegerValue("r_fullscreen") )
	{
		if( in_nograb->modified || !mouseActive )
		{
			if( in_nograb->integer )
				SDL_WM_GrabInput( SDL_GRAB_OFF );
			else
				SDL_WM_GrabInput( SDL_GRAB_ON );

			in_nograb->modified = qfalse;
		}
	}

	mouseActive = qtrue;
}

/*
===============
IN_DeactivateMouse
===============
*/
static void IN_DeactivateMouse( qboolean showSystemCursor )
{
	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
		return;

	// Show the cursor when the mouse is disabled and not drawing UI cursor,
	// but not when fullscreen
	if( !Cvar_VariableIntegerValue("r_fullscreen") )
		SDL_ShowCursor( showSystemCursor );

	if( !mouseAvailable )
		return;

#ifdef MACOS_X_ACCELERATION_HACK
	if (mouseActive) // mac os x mouse accel hack
	{
		if(originalMouseSpeed != -1.0)
		{
			io_connect_t mouseDev = IN_GetIOHandle();
			if(mouseDev != 0)
			{
				Com_Printf("restoring mouse acceleration to: %f\n", originalMouseSpeed);
				if(IOHIDSetAccelerationWithKey(mouseDev, CFSTR(kIOHIDMouseAccelerationType), originalMouseSpeed) != kIOReturnSuccess)
					Com_Printf("Could not re-enable mouse acceleration (failed at IOHIDSetAccelerationWithKey).\n");
				IOServiceClose(mouseDev);
			}
			else
				Com_Printf("Could not re-enable mouse acceleration (failed at IO_GetIOHandle).\n");
		}
	}
#endif

	if( mouseActive )
	{
		IN_GobbleMotionEvents( );

		SDL_WM_GrabInput( SDL_GRAB_OFF );

		// Don't warp the mouse unless the cursor is within the window
		if( SDL_GetAppState( ) & SDL_APPMOUSEFOCUS )
		{
			int x, y;
			IN_GetUIMousePosition( 0, &x, &y );
			SDL_WarpMouse( x, y );
		}

		mouseActive = qfalse;
	}
}

static int joyKeyStart[CL_MAX_SPLITVIEW] = {
	K_JOY1,
#if CL_MAX_SPLITVIEW > 1
	K_2JOY1,
#endif
#if CL_MAX_SPLITVIEW > 2
	K_3JOY1,
#endif
#if CL_MAX_SPLITVIEW > 3
	K_4JOY1,
#endif
#if CL_MAX_SPLITVIEW > 4
	K_5JOY1,
#endif
#if CL_MAX_SPLITVIEW > 5
	K_6JOY1,
#endif
#if CL_MAX_SPLITVIEW > 6
	K_7JOY1,
#endif
#if CL_MAX_SPLITVIEW > 7
	K_8JOY1
#endif
};

// We translate axes movement into keypresses
static int joy_keys[CL_MAX_SPLITVIEW][16] = {
	// Client 1
	{
		K_JOY13, K_JOY14,
		K_JOY15, K_JOY16,
		K_JOY17, K_JOY18,
		K_JOY19, K_JOY20,
		K_JOY21, K_JOY22,
		K_JOY23, K_JOY24,
		K_JOY25, K_JOY26,
		K_JOY27, K_JOY28
	},
#if CL_MAX_SPLITVIEW > 1
	// Client 2
	{
		K_2JOY17, K_2JOY18,
		K_2JOY19, K_2JOY20,
		K_2JOY21, K_2JOY22,
		K_2JOY23, K_2JOY24,
		K_2JOY25, K_2JOY26,
		K_2JOY27, K_2JOY28,
		K_2JOY29, K_2JOY30,
		K_2JOY31, K_2JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 2
	// Client 3
	{
		K_3JOY17, K_3JOY18,
		K_3JOY19, K_3JOY20,
		K_3JOY21, K_3JOY22,
		K_3JOY23, K_3JOY24,
		K_3JOY25, K_3JOY26,
		K_3JOY27, K_3JOY28,
		K_3JOY29, K_3JOY30,
		K_3JOY31, K_3JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 3
	// Client 4
	{
		K_4JOY17, K_4JOY18,
		K_4JOY19, K_4JOY20,
		K_4JOY21, K_4JOY22,
		K_4JOY23, K_4JOY24,
		K_4JOY25, K_4JOY26,
		K_4JOY27, K_4JOY28,
		K_4JOY29, K_4JOY30,
		K_4JOY31, K_4JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 4
	// Client 5
	{
		K_5JOY17, K_5JOY18,
		K_5JOY19, K_5JOY20,
		K_5JOY21, K_5JOY22,
		K_5JOY23, K_5JOY24,
		K_5JOY25, K_5JOY26,
		K_5JOY27, K_5JOY28,
		K_5JOY29, K_5JOY30,
		K_5JOY31, K_5JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 5
	// Client 6
	{
		K_6JOY17, K_6JOY18,
		K_6JOY19, K_6JOY20,
		K_6JOY21, K_6JOY22,
		K_6JOY23, K_6JOY24,
		K_6JOY25, K_6JOY26,
		K_6JOY27, K_6JOY28,
		K_6JOY29, K_6JOY30,
		K_6JOY31, K_6JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 6
	// Client 7
	{
		K_7JOY17, K_7JOY18,
		K_7JOY19, K_7JOY20,
		K_7JOY21, K_7JOY22,
		K_7JOY23, K_7JOY24,
		K_7JOY25, K_7JOY26,
		K_7JOY27, K_7JOY28,
		K_7JOY29, K_7JOY30,
		K_7JOY31, K_7JOY32
	},
#endif
#if CL_MAX_SPLITVIEW > 7
	// Client 8
	{
		K_8JOY17, K_8JOY18,
		K_8JOY19, K_8JOY20,
		K_8JOY21, K_8JOY22,
		K_8JOY23, K_8JOY24,
		K_8JOY25, K_8JOY26,
		K_8JOY27, K_8JOY28,
		K_8JOY29, K_8JOY30,
		K_8JOY31, K_8JOY32
	}
#endif
};

// translate hat events into keypresses
// the 4 highest buttons are used for the first hat ...
static int hat_keys[CL_MAX_SPLITVIEW][16] = {
	// Client 1
	{
		K_JOY29, K_JOY30, K_JOY31, K_JOY32,
		K_JOY25, K_JOY26, K_JOY27, K_JOY28,
		K_JOY21, K_JOY22, K_JOY23, K_JOY24,
		K_JOY17, K_JOY18, K_JOY19, K_JOY20
	},
#if CL_MAX_SPLITVIEW > 1
	// Client 2
	{
		K_2JOY29, K_2JOY30, K_2JOY31, K_2JOY32,
		K_2JOY25, K_2JOY26, K_2JOY27, K_2JOY28,
		K_2JOY21, K_2JOY22, K_2JOY23, K_2JOY24,
		K_2JOY17, K_2JOY18, K_2JOY19, K_2JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 2
	// Client 3
	{
		K_3JOY29, K_3JOY30, K_3JOY31, K_3JOY32,
		K_3JOY25, K_3JOY26, K_3JOY27, K_3JOY28,
		K_3JOY21, K_3JOY22, K_3JOY23, K_3JOY24,
		K_3JOY17, K_3JOY18, K_3JOY19, K_3JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 3
	// Client 4
	{
		K_4JOY29, K_4JOY30, K_4JOY31, K_4JOY32,
		K_4JOY25, K_4JOY26, K_4JOY27, K_4JOY28,
		K_4JOY21, K_4JOY22, K_4JOY23, K_4JOY24,
		K_4JOY17, K_4JOY18, K_4JOY19, K_4JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 4
	// Client 5
	{
		K_5JOY29, K_5JOY30, K_5JOY31, K_5JOY32,
		K_5JOY25, K_5JOY26, K_5JOY27, K_5JOY28,
		K_5JOY21, K_5JOY22, K_5JOY23, K_5JOY24,
		K_5JOY17, K_5JOY18, K_5JOY19, K_5JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 5
	// Client 6
	{
		K_6JOY29, K_6JOY30, K_6JOY31, K_6JOY32,
		K_6JOY25, K_6JOY26, K_6JOY27, K_6JOY28,
		K_6JOY21, K_6JOY22, K_6JOY23, K_6JOY24,
		K_6JOY17, K_6JOY18, K_6JOY19, K_6JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 6
	// Client 7
	{
		K_7JOY29, K_7JOY30, K_7JOY31, K_7JOY32,
		K_7JOY25, K_7JOY26, K_7JOY27, K_7JOY28,
		K_7JOY21, K_7JOY22, K_7JOY23, K_7JOY24,
		K_7JOY17, K_7JOY18, K_7JOY19, K_7JOY20
	},
#endif
#if CL_MAX_SPLITVIEW > 7
	// Client 8
	{
		K_8JOY29, K_8JOY30, K_8JOY31, K_8JOY32,
		K_8JOY25, K_8JOY26, K_8JOY27, K_8JOY28,
		K_8JOY21, K_8JOY22, K_8JOY23, K_8JOY24,
		K_8JOY17, K_8JOY18, K_8JOY19, K_8JOY20
	}
#endif
};

struct
{
	qboolean buttons[16];  // !!! FIXME: these might be too many.
	unsigned int oldaxes;
	int oldaaxes[MAX_JOYSTICK_AXIS];
	unsigned int oldhats;
} stick_state[CL_MAX_SPLITVIEW];

#ifdef _WIN32
/*
===============
IN_XInputLoad

Load XInput dynamically so Windows versions with different XInput runtimes
work without adding an import-library dependency to the executable.
===============
*/
static qboolean IN_XInputLoad( void )
{
	static const char *moduleNames[] = {
		"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"
	};
	int i;

	if (in_XInputGetState != NULL) {
		return qtrue;
	}
	for (i = 0; i < ARRAY_LEN(moduleNames); i++) {
		in_xinputModule = LoadLibraryA(moduleNames[i]);
		if (in_xinputModule != NULL) {
			in_XInputGetState = (DWORD (WINAPI *)( DWORD, XINPUT_STATE * ))
				GetProcAddress(in_xinputModule, "XInputGetState");
			if (in_XInputGetState != NULL) {
				return qtrue;
			}
			FreeLibrary(in_xinputModule);
			in_xinputModule = NULL;
		}
	}
	return qfalse;
}

static void IN_XInputReset( void )
{
	int i;

	in_xinputMode = qfalse;
	memset(in_xinputConnected, 0, sizeof(in_xinputConnected));
	memset(in_xinputState, 0, sizeof(in_xinputState));
	for (i = 0; i < IN_XINPUT_DEVICES; i++) {
		in_xinputDeviceMap[i] = -1;
	}
	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		in_xinputDevice[i] = -1;
	}
}

static int IN_XInputEnumerate( void )
{
	int i;
	int total = 0;

	memset(in_xinputConnected, 0, sizeof(in_xinputConnected));
	memset(in_xinputState, 0, sizeof(in_xinputState));
	for (i = 0; i < IN_XINPUT_DEVICES; i++) {
		in_xinputDeviceMap[i] = -1;
	}
	if (!IN_XInputLoad()) {
		return 0;
	}
	for (i = 0; i < IN_XINPUT_DEVICES; i++) {
		if (in_XInputGetState(i, &in_xinputState[i]) == ERROR_SUCCESS) {
			in_xinputConnected[i] = qtrue;
			in_xinputDeviceMap[total++] = i;
		}
	}
	return total;
}

static const char *IN_XInputName( int device )
{
	static const char *names[IN_XINPUT_DEVICES] = {
		"XInput Controller 1", "XInput Controller 2",
		"XInput Controller 3", "XInput Controller 4"
	};

	if (device < 0 || device >= IN_XINPUT_DEVICES || in_xinputDeviceMap[device] < 0) {
		return NULL;
	}
	return names[in_xinputDeviceMap[device]];
}

static int IN_XInputVerticalAxis( SHORT value )
{
	int result = -(int)value;
	return result > 32767 ? 32767 : result;
}

static int IN_XInputAxis( int device, int axis )
{
	const XINPUT_GAMEPAD *gamepad = &in_xinputState[device].Gamepad;

	switch (axis) {
	case 0: return gamepad->sThumbLX;
	case 1: return IN_XInputVerticalAxis(gamepad->sThumbLY);
	case 2: return ((int)gamepad->bLeftTrigger - (int)gamepad->bRightTrigger) * 128;
	case 3: return IN_XInputVerticalAxis(gamepad->sThumbRY);
	case 4: return gamepad->sThumbRX;
	default: return 0;
	}
}

static int IN_XInputButton( int device, int button )
{
	static const WORD buttonMasks[] = {
		XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
		XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
		XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
		XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB
	};

	if (button < 0 || button >= ARRAY_LEN(buttonMasks)) {
		return 0;
	}
	return (in_xinputState[device].Gamepad.wButtons & buttonMasks[button]) != 0;
}

static int IN_XInputHat( int device )
{
	WORD buttons = in_xinputState[device].Gamepad.wButtons;
	qboolean up = (buttons & XINPUT_GAMEPAD_DPAD_UP) != 0;
	qboolean down = (buttons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
	qboolean left = (buttons & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
	qboolean right = (buttons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;

	if (up && right) return SDL_HAT_RIGHTUP;
	if (down && right) return SDL_HAT_RIGHTDOWN;
	if (down && left) return SDL_HAT_LEFTDOWN;
	if (up && left) return SDL_HAT_LEFTUP;
	if (up) return SDL_HAT_UP;
	if (right) return SDL_HAT_RIGHT;
	if (down) return SDL_HAT_DOWN;
	if (left) return SDL_HAT_LEFT;
	return SDL_HAT_CENTERED;
}
#endif

/*
===============
IN_SDLGameControllerActive

sdl12-compat reports an SDL 1.2 version with its compatibility release as the
patch number. Only use the normalized layout when that runtime and its SDL2
GameController database are active; classic SDL 1.2 ignores the environment.
===============
*/
static qboolean IN_SDLGameControllerActive( void )
{
	const SDL_version *linked = SDL_Linked_Version();
	const char *enabled = getenv("SDL12COMPAT_USE_GAME_CONTROLLERS");

	return linked && enabled && atoi(enabled) &&
		linked->major == 1 && linked->minor == 2 && linked->patch >= 50;
}

static int IN_SDLGameControllerButton( int button )
{
	// XInput-style buttons to SDL_GameControllerButton values.
	static const Uint8 buttonMap[] = { 0, 1, 2, 3, 9, 10, 4, 6, 7, 8 };

	if (button < 0 || button >= ARRAY_LEN(buttonMap)) {
		return -1;
	}
	return buttonMap[button];
}

static int IN_SDLGameControllerAxis( SDL_Joystick *joystick, int axis )
{
	// SDL2 order: LX, LY, RX, RY, left trigger, right trigger.
	switch (axis) {
	case 0: return SDL_JoystickGetAxis(joystick, 0);
	case 1: return SDL_JoystickGetAxis(joystick, 1);
	case 2: // Combined triggers; right trigger remains negative for attack.
		return SDL_JoystickGetAxis(joystick, 4) - SDL_JoystickGetAxis(joystick, 5);
	case 3: return SDL_JoystickGetAxis(joystick, 3);
	case 4: return SDL_JoystickGetAxis(joystick, 2);
	default: return 0;
	}
}

static int IN_SDLGameControllerHat( SDL_Joystick *joystick )
{
	qboolean up = SDL_JoystickGetButton(joystick, 11) != 0;
	qboolean down = SDL_JoystickGetButton(joystick, 12) != 0;
	qboolean left = SDL_JoystickGetButton(joystick, 13) != 0;
	qboolean right = SDL_JoystickGetButton(joystick, 14) != 0;

	if (up && right) return SDL_HAT_RIGHTUP;
	if (down && right) return SDL_HAT_RIGHTDOWN;
	if (down && left) return SDL_HAT_LEFTDOWN;
	if (up && left) return SDL_HAT_LEFTUP;
	if (up) return SDL_HAT_UP;
	if (right) return SDL_HAT_RIGHT;
	if (down) return SDL_HAT_DOWN;
	if (left) return SDL_HAT_LEFT;
	return SDL_HAT_CENTERED;
}

/*
===============
IN_PlayStationControllerName

SDL 1.2 exposes DualShock 4 and DualSense controllers through their raw
DirectInput layout. Detect Sony's Windows driver names without changing other pads.
===============
*/
static qboolean IN_PlayStationControllerName( const char *name )
{
	if (!name) {
		return qfalse;
	}
	return Q_stristr(name, "wireless controller") != NULL ||
		Q_stristr(name, "dualshock 4") != NULL ||
		Q_stristr(name, "dualsense") != NULL ||
		Q_stristr(name, "ps4") != NULL ||
		Q_stristr(name, "ps5") != NULL ||
		Q_stristr(name, "playstation 4") != NULL ||
		Q_stristr(name, "playstation 5") != NULL;
}

static int IN_PlayStationTrigger( int value )
{
	// SDL's DirectInput triggers run from released -32768 to pressed 32767.
	return (value + 32768) >> 8;
}

static int IN_PlayStationAxis( SDL_Joystick *joystick, int axis )
{
	switch (axis) {
	case 0: return SDL_JoystickGetAxis(joystick, 0); // left X
	case 1: return SDL_JoystickGetAxis(joystick, 1); // left Y, negative up
	case 2: // combined triggers, right trigger negative like XInput
		return (IN_PlayStationTrigger(SDL_JoystickGetAxis(joystick, 3)) -
			IN_PlayStationTrigger(SDL_JoystickGetAxis(joystick, 4))) * 128;
	case 3: return SDL_JoystickGetAxis(joystick, 5); // right Y, negative up
	case 4: return SDL_JoystickGetAxis(joystick, 2); // right X
	default: return 0;
	}
}

static int IN_PlayStationButton( int button )
{
	// Normalized A/B/X/Y, shoulders, Back/Start and stick clicks to raw DS4/DS5.
	static const Uint8 buttonMap[] = { 1, 2, 0, 3, 4, 5, 8, 9, 10, 11 };

	if (button < 0 || button >= ARRAY_LEN(buttonMap)) {
		return -1;
	}
	return buttonMap[button];
}

static int IN_JoystickNumButtons( int joy )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return 10;
#endif
	if (in_sdlGameControllerMode) return 10;
	if (stickPlayStationLayout[joy]) return 10;
	return SDL_JoystickNumButtons(stick[joy]);
}

static int IN_JoystickNumHats( int joy )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return 1;
#endif
	if (in_sdlGameControllerMode) return 1;
	return SDL_JoystickNumHats(stick[joy]);
}

static int IN_JoystickNumAxes( int joy )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return 5;
#endif
	if (in_sdlGameControllerMode) return 5;
	if (stickPlayStationLayout[joy]) return 5;
	return SDL_JoystickNumAxes(stick[joy]);
}

static int IN_JoystickNumBalls( int joy )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return 0;
#endif
	if (in_sdlGameControllerMode) return 0;
	return SDL_JoystickNumBalls(stick[joy]);
}

static int IN_JoystickGetButton( int joy, int button )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return IN_XInputButton(in_xinputDevice[joy], button);
#endif
	if (in_sdlGameControllerMode) {
		button = IN_SDLGameControllerButton(button);
		if (button < 0) return 0;
	} else if (stickPlayStationLayout[joy]) {
		button = IN_PlayStationButton(button);
		if (button < 0) return 0;
	}
	return SDL_JoystickGetButton(stick[joy], button);
}

static int IN_JoystickGetHat( int joy, int hat )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return IN_XInputHat(in_xinputDevice[joy]);
#endif
	if (in_sdlGameControllerMode) return IN_SDLGameControllerHat(stick[joy]);
	return SDL_JoystickGetHat(stick[joy], hat);
}

static int IN_JoystickGetAxis( int joy, int axis )
{
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) return IN_XInputAxis(in_xinputDevice[joy], axis);
#endif
	if (in_sdlGameControllerMode) return IN_SDLGameControllerAxis(stick[joy], axis);
	if (stickPlayStationLayout[joy]) return IN_PlayStationAxis(stick[joy], axis);
	return SDL_JoystickGetAxis(stick[joy], axis);
}

/*
===============
IN_InitJoystick
===============
*/
static void IN_InitJoystick( void )
{
	int i = 0;
	int j = 0;
	int device = 0;
	int total = 0;
	int deviceLimit = 0;
	int assignedDevices[CL_MAX_SPLITVIEW];
	int numAssigned = 0;
	char buf[16384] = "";
	qboolean joyEnabled = qfalse;
	qboolean alreadyAssigned = qfalse;

	// SDL 1.2 caches its device list until the joystick subsystem restarts.
	// If no device could be opened, IN_CheckJoystickHotplug retries later.
	joystickRescanTime = Sys_Milliseconds() + IN_JOYSTICK_RESCAN_INTERVAL;
	in_sdlGameControllerMode = IN_SDLGameControllerActive();
	if (in_sdlGameControllerMode) {
		Com_Printf("Using SDL2 GameController database mappings.\n");
	}
#ifdef _WIN32
	IN_XInputReset();
#endif

	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		if (stick[i] != NULL)
			SDL_JoystickClose(stick[i]);

		stick[i] = NULL;
		stickPlayStationLayout[i] = qfalse;
		memset(&stick_state[i], '\0', sizeof (stick_state[i]));

		if( in_joystick[i]->integer ) {
			joyEnabled = qtrue;
		}
	}

	if (!SDL_WasInit(SDL_INIT_JOYSTICK))
	{
		Com_DPrintf("Calling SDL_Init(SDL_INIT_JOYSTICK)...\n");
		if (SDL_Init(SDL_INIT_JOYSTICK) == -1)
		{
			Com_DPrintf("SDL_Init(SDL_INIT_JOYSTICK) failed: %s\n", SDL_GetError());
		} else {
			Com_DPrintf("SDL_Init(SDL_INIT_JOYSTICK) passed.\n");
		}
	}

	total = SDL_NumJoysticks();
	Com_DPrintf("%d possible SDL joysticks\n", total);
	deviceLimit = total;
#ifdef _WIN32
	// Some Windows XInput devices are not exposed by SDL 1.2. Use the native
	// API only when SDL has no devices, preventing duplicate controller input.
	if (total == 0) {
		total = IN_XInputEnumerate();
		in_xinputMode = total > 0;
		if (in_xinputMode) {
			deviceLimit = total;
			Com_DPrintf("%d XInput controllers available\n", total);
		}
	}
#endif

	// Print list and build cvar to allow ui to select joystick.
	for (i = 0; i < deviceLimit; i++)
	{
		const char *name;
#ifdef _WIN32
		name = in_xinputMode ? IN_XInputName(i) : SDL_JoystickName(i);
#else
		name = SDL_JoystickName(i);
#endif
		if (name) {
			Q_strcat(buf, sizeof(buf), name);
			Q_strcat(buf, sizeof(buf), "\n");
		}
	}

	Cvar_Get( "in_availableJoysticks", buf, CVAR_ROM );
	Cvar_Set( "in_availableJoysticks", buf );

	if ( !joyEnabled ) {
		Com_DPrintf( "Joystick is not active.\n" );
		SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
		return;
	}

	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		if( !in_joystick[i]->integer ) {
			continue;
		}

		device = in_joystickNo[i]->integer;
		alreadyAssigned = qfalse;
		for (j = 0; j < numAssigned; j++) {
			if (assignedDevices[j] == device) {
				alreadyAssigned = qtrue;
				break;
			}
		}

		// Prefer the configured device, then fall back to the first device
		// which is valid and has not already been assigned to a player.
		if (device < 0 || device >= deviceLimit || alreadyAssigned) {
			for (device = 0; device < deviceLimit; device++) {
				alreadyAssigned = qfalse;
				for (j = 0; j < numAssigned; j++) {
					if (assignedDevices[j] == device) {
						alreadyAssigned = qtrue;
						break;
					}
				}
				if (!alreadyAssigned) {
					break;
				}
			}
		}

		if (device < 0 || device >= deviceLimit) {
			Com_DPrintf( "No unused joystick available for player %d.\n", i+1 );
			continue;
		}

		if (in_joystickNo[i]->integer != device) {
			Cvar_Set( Com_LocalClientCvarName(i, "in_joystickNo"), va("%d", device) );
		}

		// Reserve failed devices too, so the next player tries another one.
		assignedDevices[numAssigned++] = device;
#ifdef _WIN32
		if (in_xinputMode) {
			in_xinputDevice[i] = in_xinputDeviceMap[device];
			Com_Printf("XInput controller %d opened for player %d\n",
				in_xinputDevice[i] + 1, i + 1);
			Com_DPrintf("Axes:       5\nHats:       1\nButtons:    10\nBalls:      0\n");
			Com_DPrintf("Use Analog: %s\n", in_joystickUseAnalog[i]->integer ? "Yes" : "No");
			continue;
		}
#endif
		stick[i] = SDL_JoystickOpen( device );

		if (stick[i] == NULL) {
			Com_Printf( "Could not open joystick %d for player %d: %s\n", device, i+1, SDL_GetError() );
			continue;
		}

#ifdef _WIN32
		if (!in_sdlGameControllerMode) {
			stickPlayStationLayout[i] = IN_PlayStationControllerName(SDL_JoystickName(device));
		}
#endif
		Com_Printf( "Joystick %d opened for player %d: %s\n", device, i+1, SDL_JoystickName(device) );
		if (stickPlayStationLayout[i]) {
			Com_DPrintf("Using PlayStation button and axis layout (Options is Start).\n");
		}
		Com_DPrintf( "Axes:       %d\n", SDL_JoystickNumAxes(stick[i]) );
		Com_DPrintf( "Hats:       %d\n", SDL_JoystickNumHats(stick[i]) );
		Com_DPrintf( "Buttons:    %d\n", SDL_JoystickNumButtons(stick[i]) );
		Com_DPrintf( "Balls:      %d\n", SDL_JoystickNumBalls(stick[i]) );
		Com_DPrintf( "Use Analog: %s\n", in_joystickUseAnalog[i]->integer ? "Yes" : "No" );
	}

	SDL_JoystickEventState(SDL_QUERY);
}

/*
===============
IN_ShutdownJoystick
===============
*/
static void IN_ShutdownJoystick( void )
{
	int		i;

	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		if (stick[i]) {
			SDL_JoystickClose(stick[i]);
			stick[i] = NULL;
		}
		stickPlayStationLayout[i] = qfalse;
	}
#ifdef _WIN32
	IN_XInputReset();
#endif

	SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}

/*
===============
IN_CheckJoystickHotplug

SDL 1.2 has no hotplug events and SDL_NumJoysticks keeps returning the list
created by subsystem initialization. Retry only while no joystick is open so
automatic rediscovery cannot reset controls that are already in use.
===============
*/
static void IN_CheckJoystickHotplug( void )
{
	int i;
	int now;
	qboolean joyEnabled = qfalse;

	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		if (stick[i] != NULL) {
			return;
		}
#ifdef _WIN32
		if (in_xinputDevice[i] >= 0 && in_xinputConnected[in_xinputDevice[i]]) {
			return;
		}
#endif
		if (in_joystick[i]->integer) {
			joyEnabled = qtrue;
		}
	}

	if (!joyEnabled) {
		return;
	}

	now = Sys_Milliseconds();
	if (joystickRescanTime > now) {
		return;
	}
	joystickRescanTime = now + IN_JOYSTICK_RESCAN_INTERVAL;

	Com_DPrintf("Rescanning for connected joysticks...\n");
	IN_ShutdownJoystick();
	IN_InitJoystick();
}

/*
===============
IN_ControllerOwnsMenu

Mirror UI_MenuPlayer without allowing controller motion to assign ownership.
===============
*/
static qboolean IN_ControllerOwnsMenu( int joy )
{
	int mask;
	int menuPlayer;
	qboolean hubLobby;

	if ( !CL_ControllerProfileAccepted( joy ) ) {
		return qfalse;
	}

	hubLobby = Cvar_VariableIntegerValue( "padhub_connected" ) != 0 &&
		Cvar_VariableIntegerValue( "padhub_players" ) != 0;
	mask = Cvar_VariableIntegerValue( hubLobby ? "padhub_players" : "cl_localClients" );
	if (!hubLobby) {
		mask &= Cvar_VariableIntegerValue("cl_controllerAccepted");
	}

	menuPlayer = Cvar_VariableIntegerValue( "padhub_menuPlayer" );
	if ( menuPlayer >= 1 && menuPlayer <= CL_MAX_SPLITVIEW && ( mask & ( 1 << ( menuPlayer - 1 ) ) ) ) {
		return menuPlayer == joy + 1;
	}

	menuPlayer = Cvar_VariableIntegerValue( "cl_menuPlayer" );
	if ( menuPlayer >= 1 && menuPlayer <= CL_MAX_SPLITVIEW && ( mask & ( 1 << ( menuPlayer - 1 ) ) ) ) {
		return menuPlayer == joy + 1;
	}
	return qfalse;
}

/*
===============
Controller calibration and radial stick response

Centres are measured per player. Stick pairs share a radial deadzone and are
rescaled to the outer saturation point, avoiding both drift and a second jump
when the old per-axis threshold was applied.
===============
*/
static qboolean IN_IsStickAxis( int axis )
{
	return axis == 0 || axis == 1 || axis == 3 || axis == 4;
}

static int IN_CenteredStickAxis( int joy, int axis )
{
	int centerIndex;
	int center = 0;
	int value = IN_JoystickGetAxis(joy, axis);

	switch (axis) {
	case 0: centerIndex = 0; break;
	case 1: centerIndex = 1; break;
	case 3: centerIndex = 2; break;
	case 4: centerIndex = 3; break;
	default: return value;
	}
	if (in_joystickCenter[joy][centerIndex]) {
		center = in_joystickCenter[joy][centerIndex]->integer;
	}
	return value - center;
}

static int IN_ClampStickValue( float value )
{
	if (value > 32767.0f) return 32767;
	if (value < -32767.0f) return -32767;
	return (int)value;
}

static void IN_ShapeStick( int joy, int xAxis, int yAxis, int *xOut, int *yOut )
{
	float x = IN_CenteredStickAxis(joy, xAxis) / 32767.0f;
	float y = IN_CenteredStickAxis(joy, yAxis) / 32767.0f;
	float magnitude = sqrtf(x * x + y * y);
	float deadzone = in_joystickThreshold[joy]->value;
	float saturation = in_joystickSaturation[joy] ? in_joystickSaturation[joy]->value : 0.95f;
	float scale;

	if (deadzone < 0.05f) deadzone = 0.05f;
	if (deadzone > 0.50f) deadzone = 0.50f;
	if (saturation < deadzone + 0.10f) saturation = deadzone + 0.10f;
	if (saturation > 1.00f) saturation = 1.00f;
	if (magnitude <= deadzone || magnitude <= 0.00001f) {
		*xOut = *yOut = 0;
		return;
	}

	scale = (magnitude - deadzone) / (saturation - deadzone);
	if (scale > 1.0f) scale = 1.0f;
	scale /= magnitude;
	*xOut = IN_ClampStickValue(x * scale * 32767.0f);
	*yOut = IN_ClampStickValue(y * scale * 32767.0f);
}

static void IN_PrepareJoystickAxes( int joy, int total, int *axes )
{
	int i;

	if (total > 16) total = 16;
	for (i = 0; i < total; i++) {
		axes[i] = IN_JoystickGetAxis(joy, i);
	}
	if (total > 4) {
		IN_ShapeStick(joy, 0, 1, &axes[0], &axes[1]);
		IN_ShapeStick(joy, 3, 4, &axes[3], &axes[4]);
	}
}

static void IN_SetCalibrationStatus( int joy, const char *status )
{
	Cvar_Set(Com_LocalClientCvarName(joy, "in_joystickCalibrationStatus"), status);
}

static void IN_FinishJoystickCalibration( int joy )
{
	static const char *centerNames[] = {
		"in_joystickCenterLX", "in_joystickCenterLY",
		"in_joystickCenterRX", "in_joystickCenterRY"
	};
	int centers[4];
	int i;
	int largestDrift = 0;
	qboolean moved = qfalse;
	float deadzone;

	in_calibration[joy].active = qfalse;
	Cvar_SetValue(Com_LocalClientCvarName(joy, "in_joystickCalibrating"), 0);
	if (in_calibration[joy].samples < 8) {
		IN_SetCalibrationStatus(joy, "CALIBRATION FAILED - TRY AGAIN");
		return;
	}

	for (i = 0; i < 4; i++) {
		int range = in_calibration[joy].maximum[i] - in_calibration[joy].minimum[i];
		int drift;
		centers[i] = (int)(in_calibration[joy].sum[i] / in_calibration[joy].samples);
		drift = abs(in_calibration[joy].minimum[i] - centers[i]);
		if (abs(in_calibration[joy].maximum[i] - centers[i]) > drift) {
			drift = abs(in_calibration[joy].maximum[i] - centers[i]);
		}
		if (drift > largestDrift) largestDrift = drift;
		if (range > 12000) moved = qtrue;
	}
	if (moved) {
		IN_SetCalibrationStatus(joy, "STICK MOVED - RELEASE BOTH AND RETRY");
		return;
	}

	for (i = 0; i < 4; i++) {
		Cvar_SetValue(Com_LocalClientCvarName(joy, centerNames[i]), centers[i]);
	}
	deadzone = 0.06f + 2.0f * largestDrift / 32767.0f;
	if (deadzone < 0.08f) deadzone = 0.08f;
	if (deadzone > 0.30f) deadzone = 0.30f;
	Cvar_SetValue(Com_LocalClientCvarName(joy, "in_joystickThreshold"), deadzone);
	IN_SetCalibrationStatus(joy, va("CALIBRATED - DEADZONE %.2f", deadzone));
	Com_Printf("Controller %d calibrated; deadzone %.2f.\n", joy + 1, deadzone);
}

static void IN_UpdateJoystickCalibration( int joy )
{
	static const Uint8 axisMap[] = { 0, 1, 3, 4 };
	int i;

	if (!in_calibration[joy].active) return;
	if (Sys_Milliseconds() >= in_calibration[joy].endTime) {
		IN_FinishJoystickCalibration(joy);
		return;
	}

	for (i = 0; i < 4; i++) {
		int value = IN_JoystickGetAxis(joy, axisMap[i]);
		in_calibration[joy].sum[i] += value;
		if (!in_calibration[joy].samples) {
			in_calibration[joy].minimum[i] = in_calibration[joy].maximum[i] = value;
		} else {
			if (value < in_calibration[joy].minimum[i]) in_calibration[joy].minimum[i] = value;
			if (value > in_calibration[joy].maximum[i]) in_calibration[joy].maximum[i] = value;
		}
	}
	in_calibration[joy].samples++;
}

static void IN_CalibrateController_f( void )
{
	int joy;
	qboolean available;

	if (Cmd_Argc() != 2) {
		Com_Printf("Usage: calibratecontroller <player 1-8>; release both sticks first.\n");
		return;
	}
	joy = atoi(Cmd_Argv(1)) - 1;
	if (joy < 0 || joy >= CL_MAX_SPLITVIEW) {
		Com_Printf("Controller player must be between 1 and %d.\n", CL_MAX_SPLITVIEW);
		return;
	}
	available = stick[joy] != NULL;
#ifdef _WIN32
	if (in_xinputDevice[joy] >= 0) available = qtrue;
#endif
	if (!available) {
		IN_SetCalibrationStatus(joy, "NO CONTROLLER ASSIGNED");
		return;
	}

	memset(&in_calibration[joy], 0, sizeof(in_calibration[joy]));
	in_calibration[joy].active = qtrue;
	in_calibration[joy].endTime = Sys_Milliseconds() + IN_JOYSTICK_CALIBRATION_TIME;
	Cvar_SetValue(Com_LocalClientCvarName(joy, "in_joystickCalibrating"), 1);
	IN_SetCalibrationStatus(joy, "CALIBRATING - KEEP BOTH STICKS RELEASED");
}

/*
===============
IN_JoyMove
===============
*/
static void IN_JoyMove( void )
{
	unsigned int axes;
	unsigned int hats;
	int total = 0;
	int i = 0;
	int joy;
	qboolean anyJoystick = qfalse;
	qboolean anySDLJoystick = qfalse;

	for (joy = 0; joy < CL_MAX_SPLITVIEW; joy++) {
		if (stick[joy]) {
			anyJoystick = anySDLJoystick = qtrue;
		}
#ifdef _WIN32
		if (in_xinputDevice[joy] >= 0) {
			anyJoystick = qtrue;
		}
#endif
	}

	if (!anyJoystick) {
		return;
	}

	if (anySDLJoystick) {
		SDL_JoystickUpdate();
	}
#ifdef _WIN32
	if (in_xinputMode) {
		IN_XInputEnumerate();
	}
#endif

	for (joy = 0; joy < CL_MAX_SPLITVIEW; joy++) {
		int calibratedAxes[16];
		if (!stick[joy]
#ifdef _WIN32
			&& in_xinputDevice[joy] < 0
#endif
			) {
			continue;
		}

		IN_UpdateJoystickCalibration(joy);
		if (in_calibration[joy].active) {
			continue;
		}

		// Axis and hat state belongs to this controller, not the previous one.
		axes = 0;
		hats = 0;

		// update the ball state.
		total = IN_JoystickNumBalls(joy);
		if (total > 0)
		{
			int balldx = 0;
			int balldy = 0;
			for (i = 0; i < total; i++)
			{
				int dx = 0;
				int dy = 0;
				SDL_JoystickGetBall(stick[joy], i, &dx, &dy);
				balldx += dx;
				balldy += dy;
			}
			if ((balldx || balldy) && CL_ControllerProfileAccepted(joy))
			{
				// !!! FIXME: is this good for stick balls, or just mice?
				// Scale like the mouse input...
				if (abs(balldx) > 1)
					balldx *= 2;
				if (abs(balldy) > 1)
					balldy *= 2;
				Com_QueueEvent( 0, SE_MOUSE + joy, balldx, balldy, 0, NULL );
			}
		}

		// now query the stick buttons...
		total = IN_JoystickNumButtons(joy);
		if (total > 0)
		{
			if (total > ARRAY_LEN(stick_state[joy].buttons))
				total = ARRAY_LEN(stick_state[joy].buttons);
			for (i = 0; i < total; i++)
			{
				qboolean pressed = (IN_JoystickGetButton(joy, i) != 0);
				if (pressed != stick_state[joy].buttons[i])
				{
					Com_QueueEvent( 0, SE_KEY, joyKeyStart[joy] + i, pressed, 0, NULL );
					stick_state[joy].buttons[i] = pressed;
				}
			}
		}

		// look at the hats...
		total = IN_JoystickNumHats(joy);
		if (total > 0)
		{
			if (total > 4) total = 4;
			for (i = 0; i < total; i++)
			{
				((Uint8 *)&hats)[i] = IN_JoystickGetHat(joy, i);
			}
		}

		// update hat state
		if (hats != stick_state[joy].oldhats)
		{
			for( i = 0; i < 4; i++ ) {
				if( ((Uint8 *)&hats)[i] != ((Uint8 *)&stick_state[joy].oldhats)[i] )
				{
					// release event
					switch( ((Uint8 *)&stick_state[joy].oldhats)[i] )
					{
						case SDL_HAT_UP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qfalse, 0, NULL );
							break;
						case SDL_HAT_RIGHT:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qfalse, 0, NULL );
							break;
						case SDL_HAT_DOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qfalse, 0, NULL );
							break;
						case SDL_HAT_LEFT:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qfalse, 0, NULL );
							break;
						case SDL_HAT_RIGHTUP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qfalse, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qfalse, 0, NULL );
							break;
						case SDL_HAT_RIGHTDOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qfalse, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qfalse, 0, NULL );
							break;
						case SDL_HAT_LEFTUP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qfalse, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qfalse, 0, NULL );
							break;
						case SDL_HAT_LEFTDOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qfalse, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qfalse, 0, NULL );
							break;
						default:
							break;
					}
					// press event
					switch( ((Uint8 *)&hats)[i] ) {
						case SDL_HAT_UP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qtrue, 0, NULL );
							break;
						case SDL_HAT_RIGHT:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qtrue, 0, NULL );
							break;
						case SDL_HAT_DOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qtrue, 0, NULL );
							break;
						case SDL_HAT_LEFT:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qtrue, 0, NULL );
							break;
						case SDL_HAT_RIGHTUP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qtrue, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qtrue, 0, NULL );
							break;
						case SDL_HAT_RIGHTDOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qtrue, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 1], qtrue, 0, NULL );
							break;
						case SDL_HAT_LEFTUP:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 0], qtrue, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qtrue, 0, NULL );
							break;
						case SDL_HAT_LEFTDOWN:
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 2], qtrue, 0, NULL );
							Com_QueueEvent( 0, SE_KEY, hat_keys[joy][4*i + 3], qtrue, 0, NULL );
							break;
						default:
							break;
					}
				}
			}
		}

		// save hat state
		stick_state[joy].oldhats = hats;

		// finally, look at the axes...
		total = IN_JoystickNumAxes(joy);
		if (total > 0)
		{
			IN_PrepareJoystickAxes(joy, total, calibratedAxes);
			if (in_joystickUseAnalog[joy]->integer)
			{
				if (total > MAX_JOYSTICK_AXIS) total = MAX_JOYSTICK_AXIS;
				for (i = 0; i < total; i++)
				{
					Sint16 axis = calibratedAxes[i];
					float f = ( (float) abs(axis) ) / 32767.0f;
					
					if( !IN_IsStickAxis(i) && f < in_joystickThreshold[joy]->value ) axis = 0;

#ifdef _WIN32
					// XInput combines the triggers on axis 2. Keep analogue
					// reporting, but also expose right-trigger presses as the
					// negative axis key so the imported attack binding works.
					if ( i == 2 && axis < 0 ) {
						axes |= ( 1 << ( i * 2 ) );
					}
#endif

					if ( axis != stick_state[joy].oldaaxes[i] )
					{
						Com_QueueEvent( 0, SE_JOYSTICK_AXIS + joy, i, axis, 0, NULL );
						stick_state[joy].oldaaxes[i] = axis;
					}
				}
			}
			else
			{
				if (total > 16) total = 16;
				for (i = 0; i < total; i++)
				{
					Sint16 axis = calibratedAxes[i];
					float f = ( (float) axis ) / 32767.0f;
					float threshold = IN_IsStickAxis(i) ? 0.02f : in_joystickThreshold[joy]->value;
					if( f < -threshold ) {
						axes |= ( 1 << ( i * 2 ) );
					} else if( f > threshold ) {
						axes |= ( 1 << ( ( i * 2 ) + 1 ) );
					}
				}
			}
		}

		// Feed calibrated owner-only motion to the shared UI cursor in both
		// digital-binding and analogue gameplay modes. Axes were already shaped.
		if ( total > 4 && ( Key_GetCatcher() & KEYCATCH_UI ) && IN_ControllerOwnsMenu( joy ) ) {
			int cursorX = calibratedAxes[4];
			int cursorY = calibratedAxes[3];
			int deltaX = (cursorX + (cursorX >= 0 ? 1024 : -1024)) / 2048;
			int deltaY = (cursorY + (cursorY >= 0 ? 1024 : -1024)) / 2048;

			if ( deltaX || deltaY ) {
				Com_QueueEvent( 0, SE_MOUSE + joy, deltaX, deltaY, 0, NULL );
			}
		}

		/* Time to update axes state based on old vs. new. */
		if (axes != stick_state[joy].oldaxes)
		{
			for( i = 0; i < 16; i++ ) {
				if( ( axes & ( 1 << i ) ) && !( stick_state[joy].oldaxes & ( 1 << i ) ) ) {
					Com_QueueEvent( 0, SE_KEY, joy_keys[joy][i], qtrue, 0, NULL );
				}

				if( !( axes & ( 1 << i ) ) && ( stick_state[joy].oldaxes & ( 1 << i ) ) ) {
					Com_QueueEvent( 0, SE_KEY, joy_keys[joy][i], qfalse, 0, NULL );
				}
			}
		}

		/* Save for future generations. */
		stick_state[joy].oldaxes = axes;
	}
}

/*
===============
IN_ProcessEvents
===============
*/
static void IN_ProcessEvents( void )
{
	SDL_Event e;
	const char *character = NULL;
	keyNum_t key = 0;

	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
			return;

	if( Key_GetCatcher( ) == 0 && keyRepeatEnabled )
	{
		SDL_EnableKeyRepeat( 0, 0 );
		keyRepeatEnabled = qfalse;
	}
	else if( !keyRepeatEnabled )
	{
		SDL_EnableKeyRepeat( SDL_DEFAULT_REPEAT_DELAY,
			SDL_DEFAULT_REPEAT_INTERVAL );
		keyRepeatEnabled = qtrue;
	}

	while( SDL_PollEvent( &e ) )
	{
		switch( e.type )
		{
			case SDL_KEYDOWN:
				character = IN_TranslateSDLToQ3Key( &e.key.keysym, &key, qtrue );
				if( key )
					Com_QueueEvent( 0, SE_KEY, key, qtrue, 0, NULL );

				if( character )
					Com_QueueEvent( 0, SE_CHAR, *character, 0, 0, NULL );
				break;

			case SDL_KEYUP:
				IN_TranslateSDLToQ3Key( &e.key.keysym, &key, qfalse );

				if( key )
					Com_QueueEvent( 0, SE_KEY, key, qfalse, 0, NULL );
				break;

			case SDL_MOUSEMOTION:
				if( mouseActive )
					Com_QueueEvent( 0, SE_MOUSE, e.motion.xrel, e.motion.yrel, 0, NULL );
				break;

			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:
				{
					unsigned char b;
					switch( e.button.button )
					{
						case 1:   b = K_MOUSE1;     break;
						case 2:   b = K_MOUSE3;     break;
						case 3:   b = K_MOUSE2;     break;
						case 4:   b = K_MWHEELUP;   break;
						case 5:   b = K_MWHEELDOWN; break;
						case 6:   b = K_MOUSE4;     break;
						case 7:   b = K_MOUSE5;     break;
						default:  b = K_AUX1 + ( e.button.button - 8 ) % 16; break;
					}
					Com_QueueEvent( 0, SE_KEY, b,
						( e.type == SDL_MOUSEBUTTONDOWN ? qtrue : qfalse ), 0, NULL );
				}
				break;

			case SDL_QUIT:
				Cbuf_ExecuteText(EXEC_NOW, "quit Closed window\n");
				break;

			case SDL_VIDEORESIZE:
			{
				char width[32], height[32];
				Com_sprintf( width, sizeof(width), "%d", e.resize.w );
				Com_sprintf( height, sizeof(height), "%d", e.resize.h );
				Cvar_Set( "r_customwidth", width );
				Cvar_Set( "r_customheight", height );
				Cvar_Set( "r_mode", "-1" );
				/* wait until user stops dragging for 1 second, so
				   we aren't constantly recreating the GL context while
				   he tries to drag...*/
				vidRestartTime = Sys_Milliseconds() + 1000;
			}
			break;
			case SDL_ACTIVEEVENT:
				if (e.active.state & SDL_APPINPUTFOCUS) {
					Cvar_SetValue( "com_unfocused",	!e.active.gain);
				}
				if (e.active.state & SDL_APPACTIVE) {
					Cvar_SetValue( "com_minimized", !e.active.gain);
				}
				break;

			default:
				break;
		}
	}
}

/*
===============
IN_Frame
===============
*/
void IN_Frame( void )
{
	qboolean loading;
	qboolean cursorShowing;
	int x, y;

	IN_CheckJoystickHotplug( );
	IN_JoyMove( );
	IN_ProcessEvents( );

	// If not DISCONNECTED (main menu) or ACTIVE (in game), we're loading
	loading = ( clc.state != CA_DISCONNECTED && clc.state != CA_ACTIVE );
	cursorShowing = Key_GetCatcher() & KEYCATCH_UI;

	if( !Cvar_VariableIntegerValue("r_fullscreen") && ( Key_GetCatcher( ) & KEYCATCH_CONSOLE ) )
	{
		// Console is down in windowed mode
		IN_DeactivateMouse( qtrue );
	}
	else if( !Cvar_VariableIntegerValue("r_fullscreen") && loading )
	{
		// Loading in windowed mode
		IN_DeactivateMouse( qtrue );
	}
	else if( !Cvar_VariableIntegerValue("r_fullscreen") && cursorShowing )
	{
		// Showing cursor in windowed mode
		IN_DeactivateMouse( qfalse );
	}
	else if( !( SDL_GetAppState() & SDL_APPINPUTFOCUS ) )
	{
		// Window not got focus
		IN_DeactivateMouse( qtrue );
	}
	else
		IN_ActivateMouse( );

	if( !mouseActive )
	{
		SDL_GetMouseState( &x, &y );
		IN_SetUIMousePosition( 0, x, y );
	}

	/* in case we had to delay actual restart of video system... */
	if ( (vidRestartTime != 0) && (vidRestartTime < Sys_Milliseconds()) )
	{
		vidRestartTime = 0;
		Cbuf_AddText( "vid_restart" );
	}
}

/*
===============
IN_InitKeyLockStates
===============
*/
void IN_InitKeyLockStates( void )
{
	unsigned char *keystate = SDL_GetKeyState(NULL);

	keys[K_SCROLLOCK].down = keystate[SDLK_SCROLLOCK];
	keys[K_KP_NUMLOCK].down = keystate[SDLK_NUMLOCK];
	keys[K_CAPSLOCK].down = keystate[SDLK_CAPSLOCK];
}

/*
===============
IN_Init
===============
*/
void IN_Init( void )
{
	int appState;
	int i;

	if( !SDL_WasInit( SDL_INIT_VIDEO ) )
	{
		Com_Error( ERR_FATAL, "IN_Init called before SDL_Init( SDL_INIT_VIDEO )" );
		return;
	}

	Com_DPrintf( "\n------- Input Initialization -------\n" );

	in_keyboardDebug = Cvar_Get( "in_keyboardDebug", "0", CVAR_ARCHIVE );

	// mouse variables
	in_mouse = Cvar_Get( "in_mouse", "1", CVAR_ARCHIVE );
	in_nograb = Cvar_Get( "in_nograb", "0", CVAR_ARCHIVE );
	if (!in_calibrationCommandRegistered) {
		Cmd_AddCommand("calibratecontroller", IN_CalibrateController_f);
		in_calibrationCommandRegistered = qtrue;
	}

	for (i = 0; i < CL_MAX_SPLITVIEW; i++) {
		char defaultJoystickNo[16];
		qboolean legacyDisabled;

		// Older builds archived in_joystick=0 without creating a device cvar.
		// Migrate that untouched default, but preserve an explicit None selection.
		legacyDisabled = Cvar_Flags( Com_LocalClientCvarName(i, "in_joystickNo") ) == (int)CVAR_NONEXISTENT;

		Com_sprintf( defaultJoystickNo, sizeof(defaultJoystickNo), "%d", i );
		in_joystick[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystick"), "1", CVAR_ARCHIVE|CVAR_LATCH );
		in_joystickNo[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickNo"), defaultJoystickNo, CVAR_ARCHIVE );
		in_joystickDebug[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickDebug"), "0", CVAR_TEMP );
		in_joystickThreshold[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickThreshold"), "0.15", CVAR_ARCHIVE );
		in_joystickUseAnalog[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickUseAnalog"), "0", CVAR_ARCHIVE );
		in_joystickSaturation[i] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickSaturation"), "0.95", CVAR_ARCHIVE );
		in_joystickCenter[i][0] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCenterLX"), "0", CVAR_ARCHIVE );
		in_joystickCenter[i][1] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCenterLY"), "0", CVAR_ARCHIVE );
		in_joystickCenter[i][2] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCenterRX"), "0", CVAR_ARCHIVE );
		in_joystickCenter[i][3] = Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCenterRY"), "0", CVAR_ARCHIVE );
		Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCalibrationStatus"), "RELEASE STICKS AND SELECT CALIBRATE", CVAR_TEMP );
		Cvar_Get( Com_LocalClientCvarName(i, "in_joystickCalibrating"), "0", CVAR_TEMP );
		memset(&in_calibration[i], 0, sizeof(in_calibration[i]));

		if (legacyDisabled && !in_joystick[i]->integer) {
			Cvar_Set( Com_LocalClientCvarName(i, "in_joystick"), "1" );
		}
	}

#ifdef MACOS_X_ACCELERATION_HACK
	in_disablemacosxmouseaccel = Cvar_Get( "in_disablemacosxmouseaccel", "1", CVAR_ARCHIVE );
#endif

	SDL_EnableUNICODE( 1 );
	SDL_EnableKeyRepeat( SDL_DEFAULT_REPEAT_DELAY, SDL_DEFAULT_REPEAT_INTERVAL );
	keyRepeatEnabled = qtrue;

	mouseAvailable = ( in_mouse->value != 0 );
	IN_DeactivateMouse( qtrue );

	appState = SDL_GetAppState( );
	Cvar_SetValue( "com_unfocused",	!( appState & SDL_APPINPUTFOCUS ) );
	Cvar_SetValue( "com_minimized", !( appState & SDL_APPACTIVE ) );

	IN_InitKeyLockStates( );

	IN_InitJoystick( );
	Com_DPrintf( "------------------------------------\n" );
}

/*
===============
IN_Shutdown
===============
*/
void IN_Shutdown( void )
{
	IN_DeactivateMouse( qtrue );
	mouseAvailable = qfalse;

	IN_ShutdownJoystick( );
}

/*
===============
IN_Restart
===============
*/
void IN_Restart( void )
{
	IN_ShutdownJoystick( );
	IN_Init( );
}
