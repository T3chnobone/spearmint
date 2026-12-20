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
//
/*
=======================================================================

MAIN MENU

=======================================================================
*/


#include "ui_local.h"


#define ID_SINGLEPLAYER			10
#define ID_MULTIPLAYER			11
#define ID_SETUP				12
#define ID_DEMOS				13
#define ID_CINEMATICS			14
#ifndef MISSIONPACK
#define ID_TEAMARENA			15
#endif
#define ID_MODS					16
#define ID_EXIT					17

#define MAIN_BANNER_MODEL				"models/mapobjects/banner/banner5.md3"
#define MAIN_MENU_VERTICAL_SPACING		30
#define MAIN_MENU_PLAYER_Y			348
#define MAIN_MENU_PLAYER_HEIGHT		64
#define MAIN_MENU_PROFILE_LENGTH	16
#define MAIN_MENU_HUB_NAME_LENGTH	48
#define MAIN_MENU_PROFILE_HISTORY	16
#define MAIN_MENU_MAX_PROFILES		(MAIN_MENU_PROFILE_HISTORY + 2)


typedef struct {
	menuframework_s	menu;

	menutext_s		singleplayer;
	menutext_s		multiplayer;
	menutext_s		setup;
	menutext_s		demos;
	menutext_s		cinematics;
#ifndef MISSIONPACK
	menutext_s		teamArena;
#endif
	menutext_s		mods;
	menutext_s		exit;

	qhandle_t		bannerModel;
	playerInfo_t	players[MAX_SPLITVIEW];
	int				profileCursor[MAX_SPLITVIEW];
	int				joinPending;
} mainmenu_t;


static mainmenu_t s_main;

typedef struct {
	menuframework_s menu;	
	char errorMessage[4096];
} errorMessage_t;

static errorMessage_t s_errorMessage;

/*
=================
MainMenu_ExitAction
=================
*/
static void MainMenu_ExitAction( qboolean result ) {
	if( !result ) {
		return;
	}
	UI_PopMenu();
	UI_CreditMenu();
}



/*
=================
Main_MenuEvent
=================
*/
void Main_MenuEvent (void* ptr, int event) {
	if( event != QM_ACTIVATED ) {
		return;
	}

	switch( ((menucommon_s*)ptr)->id ) {
	case ID_SINGLEPLAYER:
		UI_SPLevelMenu();
		break;

	case ID_MULTIPLAYER:
		UI_ArenaServersMenu();
		break;

	case ID_SETUP:
		UI_SetupMenu();
		break;

	case ID_DEMOS:
		UI_DemosMenu();
		break;

	case ID_CINEMATICS:
		UI_CinematicsMenu();
		break;

	case ID_MODS:
		UI_ModsMenu();
		break;

#ifndef MISSIONPACK
	case ID_TEAMARENA:
		trap_Cvar_Set( "fs_game", BASETA);
		trap_Cmd_ExecuteText( EXEC_APPEND, "vid_restart;" );
		break;
#endif

	case ID_EXIT:
		UI_ConfirmMenu( "EXIT GAME?", 0, MainMenu_ExitAction );
		break;
	}
}


/*
===============
MainMenu_Cache
===============
*/
void MainMenu_Cache( void ) {
	s_main.bannerModel = trap_R_RegisterModel( MAIN_BANNER_MODEL );
}

/*
===============
MainMenu_UseHubLobby

An empty hub is equivalent to no inherited lobby, allowing local profiles.
===============
*/
static qboolean MainMenu_UseHubLobby( void ) {
	return trap_Cvar_VariableValue( "padhub_connected" ) != 0 &&
		trap_Cvar_VariableValue( "padhub_players" ) != 0;
}

/*
===============
MainMenu_LocalPlayerMask

cl_localClients also contains the engine's default single-player slot. It is
not a lobby membership until that controller has accepted a local profile.
===============
*/
static int MainMenu_LocalPlayerMask( void ) {
	return (int)trap_Cvar_VariableValue( "cl_localClients" ) &
		(int)trap_Cvar_VariableValue( "cl_controllerAccepted" );
}

/*
===============
UI_MenuPlayer
===============
*/
int UI_MenuPlayer( void ) {
	int mask = MainMenu_UseHubLobby() ? (int)trap_Cvar_VariableValue( "padhub_players" ) :
		MainMenu_LocalPlayerMask();
	int menuPlayer = (int)trap_Cvar_VariableValue( "padhub_menuPlayer" );

	if ( menuPlayer >= 1 && menuPlayer <= UI_MaxSplitView() && ( mask & ( 1 << ( menuPlayer - 1 ) ) ) ) {
		return menuPlayer;
	}

	menuPlayer = (int)trap_Cvar_VariableValue( "cl_menuPlayer" );
	if ( menuPlayer >= 1 && menuPlayer <= UI_MaxSplitView() && ( mask & ( 1 << ( menuPlayer - 1 ) ) ) ) {
		return menuPlayer;
	}
	return 0;
}

/*
===============
UI_ControllerProfileAccepted
===============
*/
qboolean UI_ControllerProfileAccepted( int player ) {
	int accepted;

	if ( player < 0 || player >= UI_MaxSplitView() ) {
		return qfalse;
	}
	if ( MainMenu_UseHubLobby() ) {
		accepted = (int)trap_Cvar_VariableValue( "padhub_players" );
	} else {
		accepted = (int)trap_Cvar_VariableValue( "cl_controllerAccepted" );
	}
	return ( accepted & ( 1 << player ) ) != 0;
}

/*
===============
MainMenu_CleanProfile

Profile names are stored in a pipe-separated archived cvar. Remove color codes,
controls, separators, and surrounding spaces before comparing or saving them.
===============
*/
static void MainMenu_CleanProfile( const char *source, char *dest ) {
	char *read;
	char *write;

	Q_strncpyz( dest, source, MAIN_MENU_PROFILE_LENGTH );
	Q_CleanStr( dest );
	read = write = dest;
	while ( *read ) {
		unsigned char c = *read++;
		if ( c >= 32 && c != 127 && c != '|' ) {
			*write++ = c;
		}
	}
	*write = '\0';

	while ( *dest == ' ' ) {
		memmove( dest, dest + 1, strlen( dest ) );
	}
	write = dest + strlen( dest );
	while ( write > dest && write[-1] == ' ' ) {
		*--write = '\0';
	}
}

/*
===============
MainMenu_AddProfile
===============
*/
static void MainMenu_AddProfile(
	char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH],
	int *count, int limit, const char *name ) {
	char cleaned[MAIN_MENU_PROFILE_LENGTH];
	int i;

	if ( *count >= limit ) {
		return;
	}
	MainMenu_CleanProfile( name, cleaned );
	if ( !cleaned[0] || !Q_stricmp( cleaned, "Guest" ) || !Q_stricmp( cleaned, "Leave" ) ) {
		return;
	}
	for ( i = 0; i < *count; i++ ) {
		if ( !Q_stricmp( profiles[i], cleaned ) ) {
			return;
		}
	}
	Q_strncpyz( profiles[*count], cleaned, MAIN_MENU_PROFILE_LENGTH );
	( *count )++;
}

/*
===============
MainMenu_RememberProfile

Keep the most recently accepted local profiles, newest first. Pad-Hub profile
changes never call this function, so inherited names are not archived locally.
===============
*/
static void MainMenu_RememberProfile( const char *profile ) {
	char archived[MAX_CVAR_VALUE_STRING];
	char updated[MAX_CVAR_VALUE_STRING] = "";
	char recent[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH];
	char cleaned[MAIN_MENU_PROFILE_LENGTH];
	char *cursor;
	int count = 0;
	int i;

	MainMenu_CleanProfile( profile, cleaned );
	if ( !cleaned[0] || !Q_stricmp( cleaned, "Guest" ) || !Q_stricmp( cleaned, "Leave" ) ) {
		return;
	}
	MainMenu_AddProfile( recent, &count, MAIN_MENU_PROFILE_HISTORY, cleaned );

	trap_Cvar_VariableStringBuffer( "ui_recentProfiles", archived, sizeof( archived ) );
	cursor = archived;
	while ( cursor && *cursor ) {
		char *separator = strchr( cursor, '|' );
		if ( separator ) {
			*separator = '\0';
		}
		MainMenu_AddProfile( recent, &count, MAIN_MENU_PROFILE_HISTORY, cursor );
		cursor = separator ? separator + 1 : NULL;
	}

	for ( i = 0; i < count; i++ ) {
		if ( i ) {
			Q_strcat( updated, sizeof( updated ), "|" );
		}
		Q_strcat( updated, sizeof( updated ), recent[i] );
	}
	trap_Cvar_Set( "ui_recentProfiles", updated );
}

/*
===============
MainMenu_BuildProfiles

Guest is always first and Leave is always last. Recently used local profiles
are followed by any legacy player names which are not already in the history.
===============
*/
static int MainMenu_BuildProfiles( char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH] ) {
	char archived[MAX_CVAR_VALUE_STRING];
	char *cursor;
	int count = 1;
	int historyCount = 0;
	int i;

	Q_strncpyz( profiles[0], "Guest", MAIN_MENU_PROFILE_LENGTH );
	trap_Cvar_VariableStringBuffer( "ui_recentProfiles", archived, sizeof( archived ) );
	cursor = archived;
	while ( cursor && *cursor && historyCount < MAIN_MENU_PROFILE_HISTORY ) {
		char *separator = strchr( cursor, '|' );
		int oldCount = count;

		if ( separator ) {
			*separator = '\0';
		}
		MainMenu_AddProfile( profiles, &count, MAIN_MENU_MAX_PROFILES - 1, cursor );
		if ( count != oldCount ) {
			historyCount++;
		}
		cursor = separator ? separator + 1 : NULL;
	}

	for ( i = 0; i < UI_MaxSplitView(); i++ ) {
		char name[MAX_CVAR_VALUE_STRING];
		trap_Cvar_VariableStringBuffer( Com_LocalClientCvarName( i, "name" ), name, sizeof( name ) );
		MainMenu_AddProfile( profiles, &count, MAIN_MENU_MAX_PROFILES - 1, name );
	}
	Q_strncpyz( profiles[count++], "Leave", MAIN_MENU_PROFILE_LENGTH );
	return count;
}

/*
===============
MainMenu_InitPlayers
===============
*/
static void MainMenu_InitPlayers( void ) {
	int i;
	int localMask = MainMenu_LocalPlayerMask();
	char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH];
	int profileCount = MainMenu_BuildProfiles( profiles );
	vec3_t viewAngles = { 0, 180, 0 };
	vec3_t moveAngles = { 0, 0, 0 };
	char model[MAX_QPATH];

	for ( i = 0; i < UI_MaxSplitView(); i++ ) {
		char name[MAIN_MENU_PROFILE_LENGTH];
		int j;

		trap_Cvar_VariableStringBuffer( Com_LocalClientCvarName( i, "model" ), model, sizeof( model ) );
		UI_PlayerInfo_SetModel( &s_main.players[i], model );
		UI_PlayerInfo_SetInfo( &s_main.players[i], LEGS_IDLE, TORSO_STAND, viewAngles, moveAngles, WP_NONE, qfalse );

		s_main.profileCursor[i] = 0;
		if ( !MainMenu_UseHubLobby() && ( localMask & ( 1 << i ) ) ) {
			trap_Cvar_VariableStringBuffer( Com_LocalClientCvarName( i, "name" ), name, sizeof( name ) );
			Q_CleanStr( name );
			for ( j = 0; j < profileCount; j++ ) {
				if ( !Q_stricmp( profiles[j], name ) ) {
					s_main.profileCursor[i] = j;
					break;
				}
			}
		}
	}
}

/*
===============
MainMenu_SelectProfile
===============
*/
static void MainMenu_SelectProfile( int player, const char *profile, qboolean controllerInput ) {
	int localMask = (int)trap_Cvar_VariableValue( "cl_localClients" );
	int acceptedMask = (int)trap_Cvar_VariableValue( "cl_controllerAccepted" );

	if ( !Q_stricmp( profile, "Leave" ) ) {
		localMask &= ~( 1 << player );
		acceptedMask &= ~( 1 << player );
		if ( (int)trap_Cvar_VariableValue( "cl_menuPlayer" ) == player + 1 ) {
			trap_Cvar_SetValue( "cl_menuPlayer", 0 );
		}
		s_main.profileCursor[player] = 0;
	} else {
		MainMenu_RememberProfile( profile );
		trap_Cvar_Set( Com_LocalClientCvarName( player, "name" ), profile );
		localMask |= 1 << player;
		if ( controllerInput ) {
			acceptedMask |= 1 << player;
		}
		if ( !UI_MenuPlayer() ) {
			trap_Cvar_SetValue( "cl_menuPlayer", player + 1 );
		}
	}
	trap_Cvar_SetValue( "cl_localClients", localMask );
	trap_Cvar_SetValue( "cl_controllerAccepted", acceptedMask );
}

/*
===============
MainMenu_RightTriggerKey

XInput's negative trigger axis is JOY17 for player one and JOY21 for the
other players. It is a gameplay axis, never a Start or profile-accept button.
===============
*/
static qboolean MainMenu_RightTriggerKey( int player, int button ) {
	return button == ( player == 0 ? 17 : 21 );
}

/*
===============
MainMenu_Key
===============
*/
sfxHandle_t MainMenu_Key( int key ) {
	int button = 0;
	int player;
	int direction = 0;
	qboolean controllerInput = UI_ControllerKey( key, &player, &button );
	qboolean accepted;
	qboolean pending;

	if ( !controllerInput ) {
		// The physical mouse and keyboard do not claim a controller lobby slot.
		return Menu_DefaultKey( &s_main.menu, key );
	}

	if ( MainMenu_RightTriggerKey( player, button ) ) {
		// Ignore the trigger even while profile selection is pending. Only the
		// actual Start button can arm joining, and only bottom face can accept.
		return menu_null_sound;
	}

	accepted = UI_ControllerProfileAccepted( player );
	if ( MainMenu_UseHubLobby() ) {
		// Hub profiles and ownership remain inherited and read-only.
		if ( !accepted || UI_MenuPlayer() != player + 1 ) {
			return menu_null_sound;
		}
		return Menu_DefaultKey( &s_main.menu, key );
	}

	if ( button == 32 || ( player == 0 && button == 13 ) || ( player > 0 && button == 17 ) ) {
		direction = -1;
	} else if ( button == 30 || ( player == 0 && button == 14 ) || ( player > 0 && button == 18 ) ) {
		direction = 1;
	}

	pending = ( s_main.joinPending & ( 1 << player ) ) != 0;
	if ( button == 8 ) {
		// Start only arms local profile selection. It never joins a player
		// by itself or activates a menu item. Owners can reopen selection to
		// change profiles or choose Leave.
		s_main.joinPending |= 1 << player;
		return menu_move_sound;
	}

	if ( pending ) {
		if ( direction ) {
			char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH];
			int profileCount = MainMenu_BuildProfiles( profiles );
			s_main.profileCursor[player] = ( s_main.profileCursor[player] + direction + profileCount ) % profileCount;
			return menu_move_sound;
		}
		if ( button == 1 ) {
			char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH];
			int profileCount = MainMenu_BuildProfiles( profiles );
			if ( s_main.profileCursor[player] < 0 || s_main.profileCursor[player] >= profileCount ) {
				s_main.profileCursor[player] = 0;
			}
			MainMenu_SelectProfile( player, profiles[s_main.profileCursor[player]], qtrue );
			s_main.joinPending &= ~( 1 << player );
			return menu_move_sound;
		}
		if ( button == 2 || button == 7 ) {
			s_main.joinPending &= ~( 1 << player );
			return menu_out_sound;
		}
		return menu_null_sound;
	}

	// No controller may operate shared menu items until it has accepted a
	// local profile and become the owner through the sequence above.
	if ( !accepted || UI_MenuPlayer() != player + 1 ) {
		return menu_null_sound;
	}
	return Menu_DefaultKey( &s_main.menu, key );
}

/*
===============
MainMenu_DrawPlayers
===============
*/
static void MainMenu_DrawPlayers( void ) {
	int i;
	int localMask = MainMenu_LocalPlayerMask();
	int hubMask = (int)trap_Cvar_VariableValue( "padhub_players" );
	int menuPlayer = UI_MenuPlayer();
	qboolean hubConnected = trap_Cvar_VariableValue( "padhub_connected" ) != 0;
	qboolean hubLobby = MainMenu_UseHubLobby();
	char profiles[MAIN_MENU_MAX_PROFILES][MAIN_MENU_PROFILE_LENGTH];
	char hubName[MAIN_MENU_HUB_NAME_LENGTH];
	int profileCount = MainMenu_BuildProfiles( profiles );
	static vec4_t hubConnectedColor = { 0.2f, 1.0f, 0.2f, 1.0f };

	trap_Cvar_VariableStringBuffer( "padhub_name", hubName, sizeof( hubName ) );
	Q_CleanStr( hubName );
	if ( !hubName[0] ) {
		Q_strncpyz( hubName, "Pad-Hub", sizeof( hubName ) );
	}
	UI_DrawString( 632, 12, va( "%s: %s", hubName, hubConnected ? "CONNECTED" : "NOT CONNECTED" ),
		UI_RIGHT | UI_SMALLFONT | UI_DROPSHADOW, hubConnected ? hubConnectedColor : text_color_disabled );
	if ( !menuPlayer ) {
		UI_DrawString( 320, 96, "START: JOIN   LEFT/RIGHT: PROFILE   BOTTOM BUTTON: ACCEPT", UI_CENTER | UI_SMALLFONT | UI_DROPSHADOW, color_yellow );
	} else if ( hubLobby ) {
		UI_DrawString( 320, 96, va( "%s LOBBY - PLAYER %d HAS MENU CONTROL", hubName, menuPlayer ),
			UI_CENTER | UI_SMALLFONT | UI_DROPSHADOW, color_white );
	} else {
		UI_DrawString( 320, 96, "RIGHT STICK: CURSOR   BOTTOM BUTTON / LEFT CLICK: SELECT",
			UI_CENTER | UI_SMALLFONT | UI_DROPSHADOW, color_white );
	}

	for ( i = 0; i < UI_MaxSplitView(); i++ ) {
		qboolean present = ( hubLobby ? hubMask : localMask ) & ( 1 << i );
		char slot[16];
		char name[MAIN_MENU_PROFILE_LENGTH] = "OPEN";
		float *color = present ? color_white : text_color_disabled;

		if ( present ) {
			float x = i * 80.0f + 2.0f;
			if ( hubLobby ) {
				trap_Cvar_VariableStringBuffer( va( "padhub_player%d", i + 1 ), name, sizeof( name ) );
			}
			if ( !hubLobby || !name[0] ) {
				trap_Cvar_VariableStringBuffer( Com_LocalClientCvarName( i, "name" ), name, sizeof( name ) );
			}
			if ( !name[0] ) {
				Q_strncpyz( name, "Guest", sizeof( name ) );
			}
			UI_DrawPlayer( x, MAIN_MENU_PLAYER_Y, 76, MAIN_MENU_PLAYER_HEIGHT, &s_main.players[i], uis.realtime / 2 );
			if ( menuPlayer == i + 1 ) {
				color = color_yellow;
			}
		} else if ( !hubLobby ) {
			if ( s_main.profileCursor[i] < 0 || s_main.profileCursor[i] >= profileCount ) {
				s_main.profileCursor[i] = 0;
			}
			Q_strncpyz( name, profiles[s_main.profileCursor[i]], sizeof( name ) );
		}

		if ( s_main.joinPending & ( 1 << i ) ) {
			color = color_yellow;
		}
		if ( menuPlayer == i + 1 ) {
			Com_sprintf( slot, sizeof( slot ), "P%d MENU", i + 1 );
		} else if ( s_main.joinPending & ( 1 << i ) ) {
			Com_sprintf( slot, sizeof( slot ), "P%d JOIN", i + 1 );
		} else {
			Com_sprintf( slot, sizeof( slot ), "P%d", i + 1 );
		}
		UI_DrawString( i * 80 + 40, 418, slot, UI_CENTER | UI_SMALLFONT, color );
		UI_DrawString( i * 80 + 40, 434, name, UI_CENTER | UI_SMALLFONT, color );
	}
}

sfxHandle_t ErrorMessage_Key(int key)
{
	trap_Cvar_Set( "com_errorMessage", "" );
	UI_MainMenu();
	return (menu_null_sound);
}

/*
===============
Main_MenuDraw
TTimo: this function is common to the main menu and errorMessage menu
===============
*/

static void Main_MenuDraw( void ) {
	refdef_t		refdef;
	refEntity_t		ent;
	vec3_t			origin;
	vec3_t			angles;
	float			adjust;
	float			x, y, w, h;
	vec4_t			color = {0.5, 0, 0, 1};

	// setup the refdef

	memset( &refdef, 0, sizeof( refdef ) );

	refdef.rdflags = RDF_NOWORLDMODEL;

	AxisClear( refdef.viewaxis );

	x = 0;
	y = 0;
	w = 640;
	h = 120;
	UI_AdjustFrom640( &x, &y, &w, &h );
	refdef.x = x;
	refdef.y = y;
	refdef.width = w;
	refdef.height = h;

	adjust = 0; // JDC: Kenneth asked me to stop this 1.0 * sin( (float)uis.realtime / 1000 );
	refdef.fov_x = 60 + adjust;
	refdef.fov_y = 19.6875 + adjust;

	refdef.time = uis.realtime;

	origin[0] = 300;
	origin[1] = 0;
	origin[2] = -32;

	trap_R_ClearScene();

	// add the model

	memset( &ent, 0, sizeof(ent) );

	adjust = 5.0 * sin( (float)uis.realtime / 5000 );
	VectorSet( angles, 0, 180 + adjust, 0 );
	AnglesToAxis( angles, ent.axis );
	ent.hModel = s_main.bannerModel;
	VectorCopy( origin, ent.origin );
	VectorCopy( origin, ent.lightingOrigin );
	ent.renderfx = RF_LIGHTING_ORIGIN | RF_NOSHADOW;
	VectorCopy( ent.origin, ent.oldorigin );

	trap_R_AddRefEntityToScene( &ent );

	trap_R_RenderScene( &refdef );
	
	if (strlen(s_errorMessage.errorMessage))
	{
		UI_DrawProportionalString_AutoWrapped( 320, 192, 600, 20, s_errorMessage.errorMessage, UI_CENTER|UI_SMALLFONT|UI_DROPSHADOW, menu_text_color );
	}
	else
	{
		// standard menu drawing
		Menu_Draw( &s_main.menu );
		MainMenu_DrawPlayers();
	}

	if (uis.demoversion) {
		UI_DrawProportionalString( 320, 372, "DEMO      FOR MATURE AUDIENCES      DEMO", UI_CENTER|UI_SMALLFONT, color );
		UI_DrawString( 320, 400, "Quake III Arena(c) 1999-2000, Id Software, Inc.  All Rights Reserved", UI_CENTER|UI_SMALLFONT, color );
	} else {
		UI_DrawString( 320, 464, "Quake III Arena(c) 1999-2000, Id Software, Inc.  All Rights Reserved", UI_CENTER|UI_SMALLFONT, color );
	}
}


#ifndef MISSIONPACK
/*
===============
UI_TeamArenaExists
===============
*/
static qboolean UI_TeamArenaExists( void ) {
	int		numdirs;
	char	dirlist[2048];
	char	*dirptr;
  char  *descptr;
	int		i;
	int		dirlen;

	numdirs = trap_FS_GetFileList( "$modlist", "", dirlist, sizeof(dirlist) );
	dirptr  = dirlist;
	for( i = 0; i < numdirs; i++ ) {
		dirlen = strlen( dirptr ) + 1;
    descptr = dirptr + dirlen;
		if (Q_stricmp(dirptr, BASETA) == 0) {
			return qtrue;
		}
    dirptr += dirlen + strlen(descptr) + 1;
	}
	return qfalse;
}
#endif


/*
===============
UI_MainMenu

The main menu only comes up when not in a game,
so make sure that the attract loop server is down
and that local cinematics are killed
===============
*/
void UI_MainMenu( void ) {
	int		y;
#ifndef MISSIONPACK
	qboolean teamArena = qfalse;
#endif
	int		style = UI_CENTER | UI_DROPSHADOW;

	trap_Cvar_Set( "sv_killserver", "1" );

	memset( &s_main, 0 ,sizeof(mainmenu_t) );
	memset( &s_errorMessage, 0 ,sizeof(errorMessage_t) );

	// com_errorMessage would need that too
	MainMenu_Cache();
	
	trap_Cvar_VariableStringBuffer( "com_errorMessage", s_errorMessage.errorMessage, sizeof(s_errorMessage.errorMessage) );
	if (strlen(s_errorMessage.errorMessage))
	{	
		s_errorMessage.menu.draw = Main_MenuDraw;
		s_errorMessage.menu.key = ErrorMessage_Key;
		s_errorMessage.menu.fullscreen = qtrue;
		s_errorMessage.menu.wrapAround = qtrue;
		s_errorMessage.menu.showlogo = qtrue;		

		trap_Key_SetCatcher( KEYCATCH_UI );
		uis.menusp = 0;
		UI_PushMenu ( &s_errorMessage.menu );
		
		return;
	}

	MainMenu_InitPlayers();

	s_main.menu.draw = Main_MenuDraw;
	s_main.menu.key = MainMenu_Key;
	s_main.menu.fullscreen = qtrue;
	s_main.menu.wrapAround = qtrue;
	s_main.menu.showlogo = qtrue;

	y = 120;
	s_main.singleplayer.generic.type		= MTYPE_PTEXT;
	s_main.singleplayer.generic.flags		= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.singleplayer.generic.x			= 320;
	s_main.singleplayer.generic.y			= y;
	s_main.singleplayer.generic.id			= ID_SINGLEPLAYER;
	s_main.singleplayer.generic.callback	= Main_MenuEvent; 
	s_main.singleplayer.string				= "SINGLE PLAYER";
	s_main.singleplayer.color				= color_red;
	s_main.singleplayer.style				= style;

	y += MAIN_MENU_VERTICAL_SPACING;
	s_main.multiplayer.generic.type			= MTYPE_PTEXT;
	s_main.multiplayer.generic.flags		= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.multiplayer.generic.x			= 320;
	s_main.multiplayer.generic.y			= y;
	s_main.multiplayer.generic.id			= ID_MULTIPLAYER;
	s_main.multiplayer.generic.callback		= Main_MenuEvent; 
	s_main.multiplayer.string				= "MULTIPLAYER";
	s_main.multiplayer.color				= color_red;
	s_main.multiplayer.style				= style;

	y += MAIN_MENU_VERTICAL_SPACING;
	s_main.setup.generic.type				= MTYPE_PTEXT;
	s_main.setup.generic.flags				= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.setup.generic.x					= 320;
	s_main.setup.generic.y					= y;
	s_main.setup.generic.id					= ID_SETUP;
	s_main.setup.generic.callback			= Main_MenuEvent; 
	s_main.setup.string						= "SETUP";
	s_main.setup.color						= color_red;
	s_main.setup.style						= style;

	y += MAIN_MENU_VERTICAL_SPACING;
	s_main.demos.generic.type				= MTYPE_PTEXT;
	s_main.demos.generic.flags				= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.demos.generic.x					= 320;
	s_main.demos.generic.y					= y;
	s_main.demos.generic.id					= ID_DEMOS;
	s_main.demos.generic.callback			= Main_MenuEvent; 
	s_main.demos.string						= "DEMOS";
	s_main.demos.color						= color_red;
	s_main.demos.style						= style;

	y += MAIN_MENU_VERTICAL_SPACING;
	s_main.cinematics.generic.type			= MTYPE_PTEXT;
	s_main.cinematics.generic.flags			= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.cinematics.generic.x				= 320;
	s_main.cinematics.generic.y				= y;
	s_main.cinematics.generic.id			= ID_CINEMATICS;
	s_main.cinematics.generic.callback		= Main_MenuEvent; 
	s_main.cinematics.string				= "CINEMATICS";
	s_main.cinematics.color					= color_red;
	s_main.cinematics.style					= style;

#ifndef MISSIONPACK
	if ( !uis.demoversion && UI_TeamArenaExists() ) {
		teamArena = qtrue;
		y += MAIN_MENU_VERTICAL_SPACING;
		s_main.teamArena.generic.type			= MTYPE_PTEXT;
		s_main.teamArena.generic.flags			= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
		s_main.teamArena.generic.x				= 320;
		s_main.teamArena.generic.y				= y;
		s_main.teamArena.generic.id				= ID_TEAMARENA;
		s_main.teamArena.generic.callback		= Main_MenuEvent; 
		s_main.teamArena.string					= "TEAM ARENA";
		s_main.teamArena.color					= color_red;
		s_main.teamArena.style					= style;
	}
#endif

	if ( !uis.demoversion ) {
		y += MAIN_MENU_VERTICAL_SPACING;
		s_main.mods.generic.type			= MTYPE_PTEXT;
		s_main.mods.generic.flags			= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
		s_main.mods.generic.x				= 320;
		s_main.mods.generic.y				= y;
		s_main.mods.generic.id				= ID_MODS;
		s_main.mods.generic.callback		= Main_MenuEvent; 
		s_main.mods.string					= "MODS";
		s_main.mods.color					= color_red;
		s_main.mods.style					= style;
	}

	y += MAIN_MENU_VERTICAL_SPACING;
	s_main.exit.generic.type				= MTYPE_PTEXT;
	s_main.exit.generic.flags				= QMF_CENTER_JUSTIFY|QMF_PULSEIFFOCUS;
	s_main.exit.generic.x					= 320;
	s_main.exit.generic.y					= y;
	s_main.exit.generic.id					= ID_EXIT;
	s_main.exit.generic.callback			= Main_MenuEvent; 
	s_main.exit.string						= "EXIT";
	s_main.exit.color						= color_red;
	s_main.exit.style						= style;

	Menu_AddItem( &s_main.menu,	&s_main.singleplayer );
	Menu_AddItem( &s_main.menu,	&s_main.multiplayer );
	Menu_AddItem( &s_main.menu,	&s_main.setup );
	Menu_AddItem( &s_main.menu,	&s_main.demos );
	Menu_AddItem( &s_main.menu,	&s_main.cinematics );
#ifndef MISSIONPACK
	if (teamArena) {
		Menu_AddItem( &s_main.menu,	&s_main.teamArena );
	}
#endif
	if ( !uis.demoversion ) {
		Menu_AddItem( &s_main.menu,	&s_main.mods );
	}
	Menu_AddItem( &s_main.menu,	&s_main.exit );             

	trap_Key_SetCatcher( KEYCATCH_UI );
	uis.menusp = 0;
	UI_PushMenu ( &s_main.menu );
		
}
