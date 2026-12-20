/*
===========================================================================
Copyright (C) 1999-2010 id Software LLC, a ZeniMax Media company.

This file is part of Spearmint Source Code.

Spearmint Source Code is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 3 of the License,
or (at your option) any later version.
===========================================================================
*/

#include "client.h"

#ifdef _WIN32
#include <windows.h>
#include <wininet.h>
#include <shellapi.h>
#endif

#define UPDATE_MANIFEST_URL "https://github.com/T3chnobone/spearmint/releases/download/latest/Spearmint-Latest.json"
#define UPDATE_SETUP_URL "https://github.com/T3chnobone/spearmint/releases/download/latest/Setup-Spearmint.ps1"
#define UPDATE_MANIFEST_SIZE 4096
#define UPDATE_VERSION_LENGTH 128
#define UPDATE_ERROR_LENGTH 192
#define UPDATE_PATH_LENGTH 512

#ifdef _WIN32
static struct {
	int checking;
	int finished;
	qboolean updateAvailable;
	char manifest[UPDATE_MANIFEST_SIZE];
	char latestVersion[UPDATE_VERSION_LENGTH];
	char error[UPDATE_ERROR_LENGTH];
	char setupPath[UPDATE_PATH_LENGTH];
} updateState;

static void CL_UpdateCopyText( char *dest, size_t destSize, const char *source ) {
	size_t length;

	if ( !destSize ) {
		return;
	}
	length = strlen( source );
	if ( length >= destSize ) {
		length = destSize - 1;
	}
	memcpy( dest, source, length );
	dest[length] = '\0';
}
#endif

/*
==================
CL_UpdateManifestVersion

Read the simple version field generated with each Windows release. Reject
controls and escapes so an unexpected response cannot become UI formatting.
==================
*/
#if defined(_WIN32) || defined(UPDATE_TEST)
static qboolean CL_UpdateManifestVersion( const char *manifest, char *version, int versionSize ) {
	const char *cursor;
	int length = 0;

	cursor = strstr( manifest, "\"version\"" );
	if ( !cursor ) {
		return qfalse;
	}
	cursor += strlen( "\"version\"" );
	while ( *cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n' ) {
		cursor++;
	}
	if ( *cursor++ != ':' ) {
		return qfalse;
	}
	while ( *cursor == ' ' || *cursor == '\t' || *cursor == '\r' || *cursor == '\n' ) {
		cursor++;
	}
	if ( *cursor++ != '"' ) {
		return qfalse;
	}

	while ( *cursor && *cursor != '"' ) {
		unsigned char c = *cursor++;
		if ( c < 32 || c == 127 || c == '\\' || length >= versionSize - 1 ) {
			return qfalse;
		}
		version[length++] = c;
	}
	if ( *cursor != '"' || !length ) {
		return qfalse;
	}
	version[length] = '\0';
	return qtrue;
}
#endif

#ifdef _WIN32
static HINTERNET CL_UpdateOpenRequest( HINTERNET *internetOut, const char *url ) {
	HINTERNET internet;
	HINTERNET request;
	DWORD status = 0;
	DWORD statusSize = sizeof( status );
	int timeout = 15000;

	*internetOut = NULL;
	internet = InternetOpenA( "Spearmint-Update/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0 );
	if ( !internet ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "Could not initialize the Windows network service." );
		return NULL;
	}
	InternetSetOptionA( internet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof( timeout ) );
	InternetSetOptionA( internet, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof( timeout ) );
	InternetSetOptionA( internet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof( timeout ) );

	request = InternetOpenUrlA( internet, url, NULL, 0,
		INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES |
		INTERNET_FLAG_NO_UI | INTERNET_FLAG_SECURE, 0 );
	if ( !request ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "Could not connect to the GitHub release." );
		InternetCloseHandle( internet );
		return NULL;
	}
	if ( !HttpQueryInfoA( request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
		&status, &statusSize, NULL ) || status != 200 ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "GitHub did not return the requested release file." );
		InternetCloseHandle( request );
		InternetCloseHandle( internet );
		return NULL;
	}

	*internetOut = internet;
	return request;
}

static qboolean CL_UpdateDownloadManifest( void ) {
	HINTERNET internet;
	HINTERNET request;
	DWORD total = 0;
	qboolean success = qfalse;

	request = CL_UpdateOpenRequest( &internet, UPDATE_MANIFEST_URL );
	if ( !request ) {
		return qfalse;
	}
	for ( ;; ) {
		DWORD received = 0;
		if ( total >= sizeof( updateState.manifest ) - 1 ) {
			CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "The release manifest is too large." );
			goto done;
		}
		if ( !InternetReadFile( request, updateState.manifest + total,
			sizeof( updateState.manifest ) - total - 1, &received ) ) {
			CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "The release manifest download was interrupted." );
			goto done;
		}
		if ( !received ) {
			break;
		}
		total += received;
	}
	updateState.manifest[total] = '\0';
	if ( !total ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "The release manifest was empty." );
		goto done;
	}
	success = qtrue;

done:
	InternetCloseHandle( request );
	InternetCloseHandle( internet );
	return success;
}

static qboolean CL_UpdateDownloadSetup( void ) {
	HINTERNET internet;
	HINTERNET request;
	HANDLE file = INVALID_HANDLE_VALUE;
	qboolean success = qfalse;

	request = CL_UpdateOpenRequest( &internet, UPDATE_SETUP_URL );
	if ( !request ) {
		return qfalse;
	}
	file = CreateFileA( updateState.setupPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
	if ( file == INVALID_HANDLE_VALUE ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "Could not create the temporary updater script." );
		goto done;
	}
	for ( ;; ) {
		char buffer[4096];
		DWORD received = 0;
		DWORD written = 0;

		if ( !InternetReadFile( request, buffer, sizeof( buffer ), &received ) ) {
			CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "The updater download was interrupted." );
			goto done;
		}
		if ( !received ) {
			break;
		}
		if ( !WriteFile( file, buffer, received, &written, NULL ) || written != received ) {
			CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "Could not save the temporary updater script." );
			goto done;
		}
	}
	success = qtrue;

done:
	if ( file != INVALID_HANDLE_VALUE ) {
		CloseHandle( file );
	}
	InternetCloseHandle( request );
	InternetCloseHandle( internet );
	if ( !success ) {
		DeleteFileA( updateState.setupPath );
		updateState.setupPath[0] = '\0';
	}
	return success;
}

static qboolean CL_UpdatePrepareSetupPath( void ) {
	char tempPath[UPDATE_PATH_LENGTH];
	DWORD length = GetTempPathA( sizeof( tempPath ), tempPath );

	if ( !length || length >= sizeof( tempPath ) || length > 400 ) {
		CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "Could not locate the Windows temporary folder." );
		return qfalse;
	}
	Com_sprintf( updateState.setupPath, sizeof( updateState.setupPath ),
		"%sSpearmint-Update-%lu.ps1", tempPath, (unsigned long)GetCurrentProcessId() );
	return qtrue;
}

static DWORD WINAPI CL_UpdateThread( LPVOID unused ) {
	(void)unused;

	if ( CL_UpdateDownloadManifest() ) {
		if ( !CL_UpdateManifestVersion( updateState.manifest, updateState.latestVersion, sizeof( updateState.latestVersion ) ) ) {
			CL_UpdateCopyText( updateState.error, sizeof( updateState.error ), "The release manifest did not contain a valid version." );
		} else if ( strcmp( updateState.latestVersion, PRODUCT_VERSION ) ) {
			if ( CL_UpdatePrepareSetupPath() && CL_UpdateDownloadSetup() ) {
				updateState.updateAvailable = qtrue;
			}
		}
	}
	InterlockedExchange( (volatile LONG *)&updateState.finished, 1 );
	return 0;
}
#endif

static void CL_UpdateCheck_f( void ) {
#ifdef _WIN32
	HANDLE thread;

	if ( updateState.checking ) {
		return;
	}
	updateState.manifest[0] = '\0';
	updateState.latestVersion[0] = '\0';
	updateState.error[0] = '\0';
	updateState.setupPath[0] = '\0';
	updateState.updateAvailable = qfalse;
	InterlockedExchange( (volatile LONG *)&updateState.finished, 0 );
	InterlockedExchange( (volatile LONG *)&updateState.checking, 1 );

	Cvar_Set( "cl_updateChecking", "1" );
	Cvar_Set( "cl_updateAvailable", "0" );
	Cvar_Set( "cl_updateStatus", "Checking GitHub for updates..." );
	Cvar_Set( "cl_updateVersion", "" );
	Cvar_Set( "cl_updateError", "" );

	thread = CreateThread( NULL, 0, CL_UpdateThread, NULL, 0, NULL );
	if ( !thread ) {
		InterlockedExchange( (volatile LONG *)&updateState.checking, 0 );
		Cvar_Set( "cl_updateChecking", "0" );
		Cvar_Set( "cl_updateStatus", "Update check failed" );
		Cvar_Set( "cl_updateError", "Could not start the update check." );
		return;
	}
	CloseHandle( thread );
#else
	Cvar_Set( "cl_updateChecking", "0" );
	Cvar_Set( "cl_updateAvailable", "0" );
	Cvar_Set( "cl_updateStatus", "Automatic updates require the Windows build" );
	Cvar_Set( "cl_updateError", "Download new versions from the GitHub release page." );
#endif
}

void CL_UpdateFrame( void ) {
#ifdef _WIN32
	if ( !updateState.checking || !updateState.finished ) {
		return;
	}
	InterlockedExchange( (volatile LONG *)&updateState.checking, 0 );
	Cvar_Set( "cl_updateChecking", "0" );
	Cvar_Set( "cl_updateVersion", updateState.latestVersion );

	if ( updateState.error[0] ) {
		Cvar_Set( "cl_updateAvailable", "0" );
		Cvar_Set( "cl_updateStatus", "Update check failed" );
		Cvar_Set( "cl_updateError", updateState.error );
		Com_Printf( "Update check failed: %s\n", updateState.error );
	} else if ( updateState.updateAvailable ) {
		Cvar_Set( "cl_updateAvailable", "1" );
		Cvar_Set( "cl_updateStatus", "Update available" );
		Cvar_Set( "cl_updateError", "" );
	} else {
		Cvar_Set( "cl_updateAvailable", "0" );
		Cvar_Set( "cl_updateStatus", "You have the latest version" );
		Cvar_Set( "cl_updateError", "" );
	}
#endif
}

static void CL_UpdateApply_f( void ) {
#ifdef _WIN32
	char exePath[UPDATE_PATH_LENGTH];
	char installDir[UPDATE_PATH_LENGTH];
	char parameters[UPDATE_PATH_LENGTH * 2 + 256];
	char *separator;
	char *otherSeparator;
	DWORD length;
	SHELLEXECUTEINFOA execute;

	if ( !Cvar_VariableIntegerValue( "cl_updateAvailable" ) || !updateState.setupPath[0] ) {
		return;
	}
	length = GetModuleFileNameA( NULL, exePath, sizeof( exePath ) );
	if ( !length || length >= sizeof( exePath ) ) {
		Cvar_Set( "cl_updateStatus", "Could not start the updater" );
		Cvar_Set( "cl_updateError", "Could not locate the running Spearmint executable." );
		return;
	}
	CL_UpdateCopyText( installDir, sizeof( installDir ), exePath );
	separator = strrchr( installDir, '\\' );
	otherSeparator = strrchr( installDir, '/' );
	if ( otherSeparator && ( !separator || otherSeparator > separator ) ) {
		separator = otherSeparator;
	}
	if ( !separator ) {
		Cvar_Set( "cl_updateStatus", "Could not start the updater" );
		Cvar_Set( "cl_updateError", "Could not locate the Spearmint installation folder." );
		return;
	}
	*separator = '\0';

	Com_sprintf( parameters, sizeof( parameters ),
		"-NoLogo -NoProfile -ExecutionPolicy Bypass -File \"%s\" -InstallDir \"%s\" -Update -NoShortcuts -WaitForProcessId %lu",
		updateState.setupPath, installDir, (unsigned long)GetCurrentProcessId() );
	memset( &execute, 0, sizeof( execute ) );
	execute.cbSize = sizeof( execute );
	execute.fMask = SEE_MASK_NOCLOSEPROCESS;
	execute.lpVerb = "open";
	execute.lpFile = "powershell.exe";
	execute.lpParameters = parameters;
	execute.lpDirectory = installDir;
	execute.nShow = SW_SHOWNORMAL;
	if ( !ShellExecuteExA( &execute ) ) {
		Cvar_Set( "cl_updateStatus", "Could not start the updater" );
		Cvar_Set( "cl_updateError", "Windows PowerShell is required to install updates." );
		return;
	}
	if ( execute.hProcess ) {
		CloseHandle( execute.hProcess );
	}
	Cvar_Set( "cl_updateStatus", "Restarting to install the update..." );
	Cbuf_AddText( "quit\n" );
#endif
}

void CL_UpdateInit( void ) {
	Cvar_Get( "cl_updateChecking", "0", CVAR_TEMP );
	Cvar_Get( "cl_updateAvailable", "0", CVAR_TEMP );
	Cvar_Get( "cl_updateStatus", "", CVAR_TEMP );
	Cvar_Get( "cl_updateVersion", "", CVAR_TEMP );
	Cvar_Get( "cl_updateError", "", CVAR_TEMP );
	Cmd_AddCommand( "checkupdate", CL_UpdateCheck_f );
	Cmd_AddCommand( "applyupdate", CL_UpdateApply_f );
}
