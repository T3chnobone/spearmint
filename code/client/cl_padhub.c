/*
===========================================================================
Copyright (C) 2026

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
===========================================================================
*/

// Non-blocking Pad-Hub client. Pad-Hub is optional; no network operation in
// this file waits for the hub or for a controller.

#include "client.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET padhubSocket_t;
typedef int padhubSockLen_t;
#define PADHUB_INVALID_SOCKET INVALID_SOCKET
#define PadHub_CloseSocket closesocket
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
typedef int padhubSocket_t;
typedef socklen_t padhubSockLen_t;
#define PADHUB_INVALID_SOCKET (-1)
#define PadHub_CloseSocket close
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define PADHUB_RETRY_MSEC 2000
#define PADHUB_INPUT_SIZE (256 * 1024)
#define PADHUB_PROFILE_LENGTH 64
#define PADHUB_NAME_LENGTH 48

typedef struct {
	padhubSocket_t sock;
	qboolean started;
	qboolean connected;
	qboolean connecting;
	int nextTry;
	int port;
	char input[PADHUB_INPUT_SIZE];
	int inputLength;
	char output[512];
	int outputLength;
	int outputPosition;

	int playerMask;
	int appliedPlayerMask;
	int menuPlayer;
	char hubName[PADHUB_NAME_LENGTH];
	char profiles[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH];
} padhubState_t;

static padhubState_t padhub;
static cvar_t *cl_padhub;
static cvar_t *cl_padhubPort;
static cvar_t *cl_padhubAutoPlayers;
static cvar_t *cl_padhubAutoProfiles;

static int PadHub_LastError( void ) {
#ifdef _WIN32
	return WSAGetLastError();
#else
	return errno;
#endif
}

static qboolean PadHub_WouldBlock( int error ) {
#ifdef _WIN32
	return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEALREADY;
#else
	return error == EWOULDBLOCK || error == EAGAIN || error == EINPROGRESS || error == EALREADY;
#endif
}

static void PadHub_SetNonBlocking( padhubSocket_t sock ) {
#ifdef _WIN32
	u_long nonBlocking = 1;
	ioctlsocket( sock, FIONBIO, &nonBlocking );
#else
	fcntl( sock, F_SETFL, fcntl( sock, F_GETFL, 0 ) | O_NONBLOCK );
#endif
}

/*
==================
Small JSON reader

Only the hub name, lobby profiles, and menu ownership are needed by the engine.
Unknown values are skipped, so Pad-Hub can add fields without breaking this client.
==================
*/
typedef struct {
	const char *cursor;
	qboolean error;
	int depth;
} padhubJson_t;

static void Json_SkipWhitespace( padhubJson_t *json ) {
	while ( *json->cursor == ' ' || *json->cursor == '\t' || *json->cursor == '\r' || *json->cursor == '\n' ) {
		json->cursor++;
	}
}

static int Json_HexDigit( char c ) {
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

static void Json_WriteUtf8( char *out, int outSize, int *used, unsigned int codepoint ) {
	unsigned char bytes[4];
	int count, i;

	if ( codepoint <= 0x7f ) {
		bytes[0] = codepoint;
		count = 1;
	} else if ( codepoint <= 0x7ff ) {
		bytes[0] = 0xc0 | ( codepoint >> 6 );
		bytes[1] = 0x80 | ( codepoint & 0x3f );
		count = 2;
	} else {
		bytes[0] = 0xe0 | ( codepoint >> 12 );
		bytes[1] = 0x80 | ( ( codepoint >> 6 ) & 0x3f );
		bytes[2] = 0x80 | ( codepoint & 0x3f );
		count = 3;
	}

	for ( i = 0; i < count; i++ ) {
		if ( out && *used + 1 < outSize ) {
			out[*used] = bytes[i];
		}
		(*used)++;
	}
}

static qboolean Json_String( padhubJson_t *json, char *out, int outSize ) {
	int used = 0;

	Json_SkipWhitespace( json );
	if ( *json->cursor != '"' ) {
		json->error = qtrue;
		return qfalse;
	}
	json->cursor++;

	while ( *json->cursor && *json->cursor != '"' ) {
		unsigned int codepoint = (unsigned char)*json->cursor++;

		if ( codepoint < 0x20 ) {
			json->error = qtrue;
			break;
		}
		if ( codepoint == '\\' ) {
			char escape;
			if ( !*json->cursor ) {
				json->error = qtrue;
				break;
			}
			escape = *json->cursor++;
			switch ( escape ) {
				case '"': case '\\': case '/': codepoint = escape; break;
				case 'b': codepoint = '\b'; break;
				case 'f': codepoint = '\f'; break;
				case 'n': codepoint = '\n'; break;
				case 'r': codepoint = '\r'; break;
				case 't': codepoint = '\t'; break;
				case 'u': {
					int i, digit;
					codepoint = 0;
					for ( i = 0; i < 4; i++ ) {
						if ( !*json->cursor ) {
							json->error = qtrue;
							break;
						}
						digit = Json_HexDigit( *json->cursor++ );
						if ( digit < 0 ) {
							json->error = qtrue;
							break;
						}
						codepoint = ( codepoint << 4 ) | digit;
					}
					break;
				}
				default:
					json->error = qtrue;
					codepoint = '?';
					break;
			}
		}

		if ( codepoint <= 0x7f ) {
			if ( out && used + 1 < outSize ) out[used] = codepoint;
			used++;
		} else {
			Json_WriteUtf8( out, outSize, &used, codepoint );
		}
	}

	if ( *json->cursor != '"' ) {
		json->error = qtrue;
	} else {
		json->cursor++;
	}
	if ( out && outSize > 0 ) {
		out[( used < outSize ) ? used : outSize - 1] = '\0';
	}
	return !json->error;
}

static double Json_Number( padhubJson_t *json ) {
	char *end;
	double value;

	Json_SkipWhitespace( json );
	value = strtod( json->cursor, &end );
	if ( end == json->cursor ) {
		json->error = qtrue;
		return 0;
	}
	json->cursor = end;
	return value;
}

static void Json_SkipValue( padhubJson_t *json );

static void Json_SkipArray( padhubJson_t *json ) {
	if ( ++json->depth > 32 ) {
		json->error = qtrue;
		return;
	}
	json->cursor++;
	Json_SkipWhitespace( json );
	if ( *json->cursor == ']' ) {
		json->cursor++;
		json->depth--;
		return;
	}
	for ( ;; ) {
		Json_SkipValue( json );
		Json_SkipWhitespace( json );
		if ( *json->cursor == ']' ) {
			json->cursor++;
			break;
		}
		if ( *json->cursor != ',' ) {
			json->error = qtrue;
			break;
		}
		json->cursor++;
	}
	json->depth--;
}

static void Json_SkipObject( padhubJson_t *json ) {
	if ( ++json->depth > 32 ) {
		json->error = qtrue;
		return;
	}
	json->cursor++;
	Json_SkipWhitespace( json );
	if ( *json->cursor == '}' ) {
		json->cursor++;
		json->depth--;
		return;
	}
	for ( ;; ) {
		Json_SkipWhitespace( json );
		Json_String( json, NULL, 0 );
		Json_SkipWhitespace( json );
		if ( *json->cursor != ':' ) {
			json->error = qtrue;
			break;
		}
		json->cursor++;
		Json_SkipValue( json );
		Json_SkipWhitespace( json );
		if ( *json->cursor == '}' ) {
			json->cursor++;
			break;
		}
		if ( *json->cursor != ',' ) {
			json->error = qtrue;
			break;
		}
		json->cursor++;
	}
	json->depth--;
}

static void Json_SkipValue( padhubJson_t *json ) {
	Json_SkipWhitespace( json );
	if ( *json->cursor == '"' ) {
		Json_String( json, NULL, 0 );
	} else if ( *json->cursor == '{' ) {
		Json_SkipObject( json );
	} else if ( *json->cursor == '[' ) {
		Json_SkipArray( json );
	} else if ( *json->cursor == '-' || ( *json->cursor >= '0' && *json->cursor <= '9' ) ) {
		Json_Number( json );
	} else if ( !strncmp( json->cursor, "true", 4 ) ) {
		json->cursor += 4;
	} else if ( !strncmp( json->cursor, "false", 5 ) ) {
		json->cursor += 5;
	} else if ( !strncmp( json->cursor, "null", 4 ) ) {
		json->cursor += 4;
	} else {
		json->error = qtrue;
	}
}

static void Json_LobbyEntry( padhubJson_t *json, int *playerMask, char profiles[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH] ) {
	int player = -1;
	char profile[PADHUB_PROFILE_LENGTH] = "";
	char person[PADHUB_PROFILE_LENGTH] = "";

	json->cursor++;
	Json_SkipWhitespace( json );
	if ( *json->cursor == '}' ) {
		json->cursor++;
		return;
	}

	for ( ;; ) {
		char key[32];
		Json_SkipWhitespace( json );
		Json_String( json, key, sizeof( key ) );
		Json_SkipWhitespace( json );
		if ( *json->cursor != ':' ) {
			json->error = qtrue;
			return;
		}
		json->cursor++;

		if ( !strcmp( key, "player" ) ) {
			player = (int)Json_Number( json );
		} else if ( !strcmp( key, "profile" ) ) {
			Json_SkipWhitespace( json );
			if ( *json->cursor == '"' ) Json_String( json, profile, sizeof( profile ) );
			else Json_SkipValue( json );
		} else if ( !strcmp( key, "person" ) ) {
			Json_SkipWhitespace( json );
			if ( *json->cursor == '"' ) Json_String( json, person, sizeof( person ) );
			else Json_SkipValue( json );
		} else {
			Json_SkipValue( json );
		}

		Json_SkipWhitespace( json );
		if ( *json->cursor == '}' ) {
			json->cursor++;
			break;
		}
		if ( *json->cursor != ',' ) {
			json->error = qtrue;
			return;
		}
		json->cursor++;
	}

	if ( player >= 1 && player <= MAX_SPLITVIEW ) {
		const char *name = person[0] ? person : profile;
		*playerMask |= 1 << ( player - 1 );
		Q_strncpyz( profiles[player - 1], name[0] ? name : va( "Player %d", player ), PADHUB_PROFILE_LENGTH );
	}
}

static void Json_Lobby( padhubJson_t *json, int *playerMask, char profiles[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH] ) {
	Json_SkipWhitespace( json );
	if ( *json->cursor != '[' ) {
		Json_SkipValue( json );
		return;
	}
	json->cursor++;
	Json_SkipWhitespace( json );
	if ( *json->cursor == ']' ) {
		json->cursor++;
		return;
	}

	for ( ;; ) {
		Json_SkipWhitespace( json );
		if ( *json->cursor == '{' ) Json_LobbyEntry( json, playerMask, profiles );
		else Json_SkipValue( json );
		Json_SkipWhitespace( json );
		if ( *json->cursor == ']' ) {
			json->cursor++;
			break;
		}
		if ( *json->cursor != ',' ) {
			json->error = qtrue;
			break;
		}
		json->cursor++;
	}
}

static void Json_Menu( padhubJson_t *json, int *menuPlayer ) {
	*menuPlayer = -1;
	Json_SkipWhitespace( json );
	if ( *json->cursor != '{' ) {
		Json_SkipValue( json );
		return;
	}
	json->cursor++;
	Json_SkipWhitespace( json );
	if ( *json->cursor == '}' ) {
		json->cursor++;
		return;
	}

	for ( ;; ) {
		char key[32];
		Json_SkipWhitespace( json );
		Json_String( json, key, sizeof( key ) );
		Json_SkipWhitespace( json );
		if ( *json->cursor != ':' ) {
			json->error = qtrue;
			return;
		}
		json->cursor++;
		if ( !strcmp( key, "player" ) ) *menuPlayer = (int)Json_Number( json );
		else Json_SkipValue( json );

		Json_SkipWhitespace( json );
		if ( *json->cursor == '}' ) {
			json->cursor++;
			break;
		}
		if ( *json->cursor != ',' ) {
			json->error = qtrue;
			break;
		}
		json->cursor++;
	}
}

static qboolean Json_ParseState( const char *line, int *playerMask, char profiles[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH], int *menuPlayer ) {
	padhubJson_t json;
	char type[16] = "";
	qboolean hasLobby = qfalse;
	int parsedMenu = -1;

	memset( &json, 0, sizeof( json ) );
	json.cursor = line;
	Json_SkipWhitespace( &json );
	if ( *json.cursor != '{' ) return qfalse;
	json.cursor++;
	Json_SkipWhitespace( &json );
	if ( *json.cursor == '}' ) return qfalse;

	for ( ;; ) {
		char key[32];
		Json_SkipWhitespace( &json );
		Json_String( &json, key, sizeof( key ) );
		Json_SkipWhitespace( &json );
		if ( *json.cursor != ':' ) return qfalse;
		json.cursor++;

		if ( !strcmp( key, "type" ) ) {
			Json_String( &json, type, sizeof( type ) );
		} else if ( !strcmp( key, "lobby" ) ) {
			*playerMask = 0;
			memset( profiles, 0, sizeof( char[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH] ) );
			Json_Lobby( &json, playerMask, profiles );
			hasLobby = qtrue;
		} else if ( !strcmp( key, "menu" ) ) {
			Json_Menu( &json, &parsedMenu );
		} else {
			Json_SkipValue( &json );
		}
		if ( json.error ) return qfalse;

		Json_SkipWhitespace( &json );
		if ( *json.cursor == '}' ) {
			json.cursor++;
			break;
		}
		if ( *json.cursor != ',' ) return qfalse;
		json.cursor++;
	}

	Json_SkipWhitespace( &json );
	if ( *json.cursor || strcmp( type, "state" ) || !hasLobby ) return qfalse;
	*menuPlayer = parsedMenu;
	return qtrue;
}

static qboolean Json_ParseWelcome( const char *line, char *hubName, int hubNameSize ) {
	padhubJson_t json;
	char type[16] = "";
	char parsedName[PADHUB_NAME_LENGTH] = "";
	qboolean hasHubName = qfalse;

	memset( &json, 0, sizeof( json ) );
	json.cursor = line;
	Json_SkipWhitespace( &json );
	if ( *json.cursor != '{' ) return qfalse;
	json.cursor++;
	Json_SkipWhitespace( &json );
	if ( *json.cursor == '}' ) return qfalse;

	for ( ;; ) {
		char key[32];
		Json_SkipWhitespace( &json );
		Json_String( &json, key, sizeof( key ) );
		Json_SkipWhitespace( &json );
		if ( *json.cursor != ':' ) return qfalse;
		json.cursor++;

		if ( !strcmp( key, "type" ) ) {
			Json_String( &json, type, sizeof( type ) );
		} else if ( !strcmp( key, "hub" ) ) {
			Json_String( &json, parsedName, sizeof( parsedName ) );
			hasHubName = qtrue;
		} else {
			Json_SkipValue( &json );
		}
		if ( json.error ) return qfalse;

		Json_SkipWhitespace( &json );
		if ( *json.cursor == '}' ) {
			json.cursor++;
			break;
		}
		if ( *json.cursor != ',' ) return qfalse;
		json.cursor++;
	}

	Json_SkipWhitespace( &json );
	if ( *json.cursor || strcmp( type, "welcome" ) || !hasHubName ) return qfalse;
	Q_CleanStr( parsedName );
	if ( !parsedName[0] ) return qfalse;
	Q_strncpyz( hubName, parsedName, hubNameSize );
	return qtrue;
}

/*
==================
Engine state and networking
==================
*/
static void PadHub_ClearAppliedPlayers( void ) {
	if ( !padhub.appliedPlayerMask ) return;

	// These slots came from the hub, not from local profile acceptance. An
	// absent hub must leave an empty local lobby rather than a phantom P1.
	Cvar_SetValue( "cl_localClients", 0 );
	Cvar_SetValue( "cl_controllerAccepted", 0 );
	Cvar_SetValue( "cl_menuPlayer", 0 );
}

static void PadHub_ApplyState( void ) {
	int i;
	char name[PADHUB_PROFILE_LENGTH];

	Cvar_Set( "padhub_connected", padhub.connected ? "1" : "0" );
	Cvar_Set( "padhub_name", padhub.hubName );
	Cvar_SetValue( "padhub_players", padhub.connected ? padhub.playerMask : 0 );
	Cvar_SetValue( "padhub_menuPlayer", padhub.connected ? padhub.menuPlayer : -1 );

	for ( i = 0; i < MAX_SPLITVIEW; i++ ) {
		qboolean present = padhub.connected && ( padhub.playerMask & ( 1 << i ) );
		Cvar_Set( va( "padhub_player%d", i + 1 ), present ? padhub.profiles[i] : "" );
		if ( present && cl_padhubAutoProfiles->integer ) {
			Q_strncpyz( name, padhub.profiles[i], sizeof( name ) );
			Q_CleanStr( name );
			if ( name[0] ) Cvar_Set( Com_LocalClientCvarName( i, "name" ), name );
		}
	}

	// A remote server uses this mask directly. The local server setup menu also
	// reads it and marks the matching slots Human instead of Open. An initially
	// empty hub leaves local menu selections alone. Withdrawing an inherited
	// lobby clears it completely; local players must explicitly join again.
	if ( padhub.connected && cl_padhubAutoPlayers->integer ) {
		if ( padhub.playerMask ) {
			Cvar_SetValue( "cl_localClients", padhub.playerMask );
		} else {
			PadHub_ClearAppliedPlayers();
		}
		padhub.appliedPlayerMask = padhub.playerMask;
	} else {
		PadHub_ClearAppliedPlayers();
		padhub.appliedPlayerMask = 0;
	}
}

static void PadHub_ClearLobby( void ) {
	padhub.playerMask = 0;
	padhub.menuPlayer = -1;
	memset( padhub.profiles, 0, sizeof( padhub.profiles ) );
	PadHub_ApplyState();
}

static void PadHub_Close( void ) {
	if ( padhub.sock != PADHUB_INVALID_SOCKET ) {
		PadHub_CloseSocket( padhub.sock );
	}
	padhub.sock = PADHUB_INVALID_SOCKET;
	if ( padhub.connected ) Com_DPrintf( "Pad-Hub disconnected\n" );
	padhub.connected = qfalse;
	padhub.connecting = qfalse;
	padhub.inputLength = 0;
	padhub.outputLength = padhub.outputPosition = 0;
	PadHub_ClearLobby();
}

static void PadHub_Connect( void ) {
	struct sockaddr_in address;
	int result, one = 1;

	padhub.sock = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
	if ( padhub.sock == PADHUB_INVALID_SOCKET ) return;
	PadHub_SetNonBlocking( padhub.sock );
	setsockopt( padhub.sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof( one ) );

	memset( &address, 0, sizeof( address ) );
	address.sin_family = AF_INET;
	address.sin_port = htons( (unsigned short)padhub.port );
	address.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
	result = connect( padhub.sock, (struct sockaddr *)&address, sizeof( address ) );
	if ( result != 0 && !PadHub_WouldBlock( PadHub_LastError() ) ) {
		PadHub_CloseSocket( padhub.sock );
		padhub.sock = PADHUB_INVALID_SOCKET;
		return;
	}
	padhub.connecting = qtrue;
}

static void PadHub_SetConnected( void ) {
	static const char hello[] = "{\"cmd\":\"hello\",\"app\":\"Spearmint\"}\n{\"cmd\":\"get\"}\n";
	padhub.connecting = qfalse;
	padhub.connected = qtrue;
	Q_strncpyz( padhub.output, hello, sizeof( padhub.output ) );
	padhub.outputLength = strlen( hello );
	padhub.outputPosition = 0;
	Com_DPrintf( "Pad-Hub connected on 127.0.0.1:%d\n", padhub.port );
	PadHub_ApplyState();
}

static qboolean PadHub_FinishConnecting( int now ) {
	fd_set writeSet, errorSet;
	struct timeval timeout;
	int result, error = 0;
	padhubSockLen_t errorLength = sizeof( error );

	FD_ZERO( &writeSet );
	FD_ZERO( &errorSet );
	FD_SET( padhub.sock, &writeSet );
	FD_SET( padhub.sock, &errorSet );
	memset( &timeout, 0, sizeof( timeout ) );
	result = select( (int)padhub.sock + 1, NULL, &writeSet, &errorSet, &timeout );
	if ( result == 0 ) {
		if ( now >= padhub.nextTry ) PadHub_Close();
		return qfalse;
	}
	getsockopt( padhub.sock, SOL_SOCKET, SO_ERROR, (char *)&error, &errorLength );
	if ( result < 0 || error != 0 || FD_ISSET( padhub.sock, &errorSet ) ) {
		PadHub_Close();
		return qfalse;
	}
	PadHub_SetConnected();
	return qtrue;
}

static qboolean PadHub_ReadMessages( void ) {
	char buffer[8192];
	qboolean stateChanged = qfalse;

	for ( ;; ) {
		int received = recv( padhub.sock, buffer, sizeof( buffer ), 0 );
		if ( received > 0 ) {
			char *newline;
			if ( received > PADHUB_INPUT_SIZE - padhub.inputLength ) {
				PadHub_Close();
				return qfalse;
			}
			memcpy( padhub.input + padhub.inputLength, buffer, received );
			padhub.inputLength += received;

			while ( ( newline = memchr( padhub.input, '\n', padhub.inputLength ) ) != NULL ) {
				int lineLength = newline - padhub.input;
				int mask = 0, menuPlayer = -1;
				char profiles[MAX_SPLITVIEW][PADHUB_PROFILE_LENGTH];
				char hubName[PADHUB_NAME_LENGTH];
				*newline = '\0';
				if ( Json_ParseWelcome( padhub.input, hubName, sizeof( hubName ) ) &&
					strcmp( padhub.hubName, hubName ) ) {
					Q_strncpyz( padhub.hubName, hubName, sizeof( padhub.hubName ) );
					stateChanged = qtrue;
				}
				if ( Json_ParseState( padhub.input, &mask, profiles, &menuPlayer ) ) {
					padhub.playerMask = mask;
					padhub.menuPlayer = menuPlayer;
					memcpy( padhub.profiles, profiles, sizeof( profiles ) );
					stateChanged = qtrue;
				}
				padhub.inputLength -= lineLength + 1;
				memmove( padhub.input, newline + 1, padhub.inputLength );
			}
			continue;
		}
		if ( received == 0 || !PadHub_WouldBlock( PadHub_LastError() ) ) {
			PadHub_Close();
			return qfalse;
		}
		break;
	}

	if ( stateChanged ) PadHub_ApplyState();
	return qtrue;
}

static qboolean PadHub_WriteMessages( void ) {
	while ( padhub.outputPosition < padhub.outputLength ) {
		int remaining = padhub.outputLength - padhub.outputPosition;
		int sent = send( padhub.sock, padhub.output + padhub.outputPosition, remaining, MSG_NOSIGNAL );
		if ( sent > 0 ) {
			padhub.outputPosition += sent;
			continue;
		}
		if ( !PadHub_WouldBlock( PadHub_LastError() ) ) {
			PadHub_Close();
			return qfalse;
		}
		break;
	}
	if ( padhub.outputPosition == padhub.outputLength ) {
		padhub.outputLength = padhub.outputPosition = 0;
	}
	return qtrue;
}

void CL_PadHubInit( void ) {
	memset( &padhub, 0, sizeof( padhub ) );
	padhub.sock = PADHUB_INVALID_SOCKET;
	padhub.menuPlayer = -1;
	Q_strncpyz( padhub.hubName, "Pad-Hub", sizeof( padhub.hubName ) );
	cl_padhub = Cvar_Get( "cl_padhub", "1", CVAR_ARCHIVE );
	cl_padhubPort = Cvar_Get( "cl_padhubPort", "27935", CVAR_ARCHIVE );
	cl_padhubAutoPlayers = Cvar_Get( "cl_padhubAutoPlayers", "1", CVAR_ARCHIVE );
	cl_padhubAutoProfiles = Cvar_Get( "cl_padhubAutoProfiles", "1", CVAR_ARCHIVE );
	Cvar_CheckRange( cl_padhub, 0, 1, qtrue );
	Cvar_CheckRange( cl_padhubPort, 1, 65535, qtrue );
	Cvar_CheckRange( cl_padhubAutoPlayers, 0, 1, qtrue );
	Cvar_CheckRange( cl_padhubAutoProfiles, 0, 1, qtrue );
	Cvar_Get( "padhub_connected", "0", CVAR_TEMP );
	Cvar_Get( "padhub_name", "Pad-Hub", CVAR_TEMP );
	Cvar_Get( "padhub_players", "0", CVAR_TEMP );
	Cvar_Get( "padhub_menuPlayer", "-1", CVAR_TEMP );
	Cvar_Get( "cl_menuPlayer", "0", CVAR_TEMP );
	// Session-only mask: a local controller is enabled by bottom-button
	// profile acceptance, not merely by being connected or pressing Start.
	Cvar_Get( "cl_controllerAccepted", "0", CVAR_TEMP );
	padhub.started = qtrue;
}

void CL_PadHubFrame( void ) {
	int now;

	if ( !padhub.started ) return;
	if ( !cl_padhub->integer ) {
		if ( padhub.sock != PADHUB_INVALID_SOCKET ) PadHub_Close();
		return;
	}
	if ( padhub.port != cl_padhubPort->integer && padhub.sock != PADHUB_INVALID_SOCKET ) {
		PadHub_Close();
	}
	padhub.port = cl_padhubPort->integer;
	now = Com_Milliseconds();

	if ( padhub.sock == PADHUB_INVALID_SOCKET ) {
		if ( now < padhub.nextTry ) return;
		padhub.nextTry = now + PADHUB_RETRY_MSEC;
		PadHub_Connect();
		if ( padhub.sock == PADHUB_INVALID_SOCKET ) return;
	}
	if ( padhub.connecting && !PadHub_FinishConnecting( now ) ) return;
	if ( !padhub.connected ) return;
	PadHub_ReadMessages();
	if ( padhub.connected ) PadHub_WriteMessages();
}

void CL_PadHubShutdown( void ) {
	if ( !padhub.started ) return;
	PadHub_Close();
	padhub.started = qfalse;
}
