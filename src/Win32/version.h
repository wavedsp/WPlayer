/************************************************************************
 *
 *  WPlayer - Version Information
 *
 *  FILE:      version.h
 *
 *  PURPOSE:   The one place the release number lives: change the three
 *             numbers below. The About dialog, VERSIONINFO, CMake's
 *             project(VERSION), the manifest and the installer all read
 *             it from here.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#define WPLAYER_VERSION_MAJOR 2
#define WPLAYER_VERSION_MINOR 1
#define WPLAYER_VERSION_PATCH 0

#define WPLAYER_VERSION_TEXT_(major, minor, patch) #major "." #minor "." #patch
#define WPLAYER_VERSION_TEXT(major, minor, patch) WPLAYER_VERSION_TEXT_(major, minor, patch)
#define WPLAYER_VERSION_STRING WPLAYER_VERSION_TEXT(WPLAYER_VERSION_MAJOR, WPLAYER_VERSION_MINOR, WPLAYER_VERSION_PATCH)
#define WPLAYER_VERSION_WSTRING L"" WPLAYER_VERSION_STRING
