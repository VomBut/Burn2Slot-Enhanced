/*-----------------------------------------------------------------
 Copyright (C) 2005 - 2017
	Michael "Chishm" Chisholm
	Dave "WinterMute" Murphy
	Claudio "sverx"

 This program is free software; you can redistribute it and/or
 modify it under the terms of the GNU General Public License
 as published by the Free Software Foundation; either version 2
 of the License, or (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.

------------------------------------------------------------------*/

#include "file_browse.h"
#include <vector>
#include <algorithm>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include <limits.h>
#include <cerrno>
#include <strings.h>

#include <nds.h>
#include "util.h"
#define iprintf printBottom


#define SCREEN_COLS 32
#define ENTRIES_PER_SCREEN 17
#define ENTRIES_START_ROW 2
#define ENTRY_PAGE_LENGTH 8

using namespace std;

struct DirEntry {
	string name;
	bool isDirectory;
    uint32_t bytes;
} ;

bool nameEndsWith (const string& name, const vector<string> extensionList) {

	if (name.size() == 0) return false;
	if (name.front() == '.') return false;

	if (extensionList.size() == 0) return true;

	for (int i = 0; i < (int)extensionList.size(); i++) {
		const string ext = extensionList.at(i);
		if (name.size() >= ext.size() && strcasecmp (name.c_str() + name.size() - ext.size(), ext.c_str()) == 0) return true;
	}
	return false;
}

bool dirEntryPredicate (const DirEntry& lhs, const DirEntry& rhs) {

	if (!lhs.isDirectory && rhs.isDirectory) {
		return false;
	}
	if (lhs.isDirectory && !rhs.isDirectory) {
		return true;
	}
	return strcasecmp(lhs.name.c_str(), rhs.name.c_str()) < 0;
}

// A directory scan is usable only after a normal EOF and successful close.
// Keep the first failure code across cleanup; never publish partial entries.
static int getDirectoryContents (vector<DirEntry>& dirContents, const vector<string>& extensionList) {
    struct stat st;
    dirContents.clear();

    errno = 0;
    DIR *pdir = opendir(".");
    if (!pdir) return errno ? errno : EIO;

    int error = 0;
    while (true) {
        errno = 0; // EOF must not inherit errno from a previous stat.
        struct dirent* pent = readdir(pdir);
        if (!pent) {
            error = errno;
            break;
        }

        // Preserve the existing per-entry filtering semantics. The directory
        // stream failures are distinct from an individual entry's stat result.
        if (stat(pent->d_name, &st) != 0) continue;
        DirEntry dirEntry;
        dirEntry.name = pent->d_name;
        dirEntry.isDirectory = S_ISDIR(st.st_mode);
        dirEntry.bytes = st.st_size>0 && uint64_t(st.st_size)<=0xffffffffu ? uint32_t(st.st_size) : 0;
        if (dirEntry.name.compare(".") != 0 && (dirEntry.isDirectory || nameEndsWith(dirEntry.name, extensionList))) {
            dirContents.push_back(dirEntry);
        }
    }

    errno = 0;
    if (closedir(pdir) != 0 && !error) error = errno ? errno : EIO;
    if (error) {
        dirContents.clear();
        return error;
    }
    sort(dirContents.begin(), dirContents.end(), dirEntryPredicate);
    return 0;
}

void showDirectoryContents (const vector<DirEntry>& dirContents, int startRow, uint32_t capacity, bool tentative, bool autoWrite, bool quick) {
	char path[PATH_MAX];


	if(!getcwd(path, PATH_MAX))strcpy(path,"?");

	// Clear the screen
	iprintf ("\x1b[2J");

	// Print the path
	if (strlen(path) < SCREEN_COLS) {
		iprintf ("%s", path);
	} else {
		iprintf ("%s", path + strlen(path) - SCREEN_COLS);
	}

	// Move to 2nd row
	iprintf ("\x1b[1;0H");
	// Print line of dashes
	if(autoWrite){
        iprintf(tr("A: папка  B: вверх  START: выход","A: folder  B: up  START: cancel"));
        if(quick)
            iprintf("\x1b[15;0H%s",tr("Только тестовый NOR и SRAM\nИгра и SAVE будут стёрты!\nL+A: запись без копии\nA: копия пока недоступна","Test NOR and SRAM only\nGame and SAVE will be erased!\nL+A: write without backup\nA: backup unavailable"));
        else iprintf("\x1b[15;0H%s",tr("Тестовый NOR, SRAM если нужен\nROM и SAVE могут быть стёрты!\nКопии сделаны, согласен\nL + A на файле: начать","Test NOR, SRAM if required\nROM/SAVE may be erased!\nBackups made, I agree\nL + A on file: start"));
    }else iprintf (tr("A: выбрать B: вверх START:назад","A: select B: up START: back"));

	// Print directory listing
	for (int i = 0; i < ((int)dirContents.size() - startRow) && i < (autoWrite?13:ENTRIES_PER_SCREEN); i++) {
		const DirEntry* entry = &dirContents.at(i + startRow);
		char entryName[SCREEN_COLS + 1];

		// Set row
		iprintf ("\x1b[%d;0H", i + ENTRIES_START_ROW);

		if (entry->isDirectory) {
			strncpy (entryName, entry->name.c_str(), SCREEN_COLS);
			entryName[SCREEN_COLS - 3] = '\0';
			iprintf (" [%s]", entryName);
		} else {
			const char status=(!capacity||tentative)?'?':entry->bytes<=capacity&&entry->bytes>0?'+':'-';
            const char* unit=entry->bytes>=1048576?"M":"K";
            unsigned long size=entry->bytes>=1048576?(entry->bytes+1048575ull)/1048576:(entry->bytes+1023ull)/1024;
            iprintf(" %.20s",entry->name.c_str());
            iprintf("\x1b[%d;22H%4lu%s %c",i+ENTRIES_START_ROW,size,unit,status);
		}
	}
}

// A failed directory change invalidates the current selection. Do not
// reuse a listing of the old directory or accept a subsequent L+A.
static string cancelDirectoryError(int error, bool listing=false) {
    if(listing){
        iprintf(tr("\x1b[2JОшибка чтения папки.\nSD errno: %d\nВыбор отменён.\n\nB/START: назад\nSELECT: экран",
                   "\x1b[2JFolder read failed.\nSD errno: %d\nSelection cancelled.\n\nB/START: back\nSELECT: screen"),error);
    }else iprintf(tr("\x1b[2JОшибка смены папки.\nSD errno: %d\nВыбор отменён.\n\nB/START: назад\nSELECT: экран",
               "\x1b[2JFolder change failed.\nSD errno: %d\nSelection cancelled.\n\nB/START: back\nSELECT: screen"),error);
    // Wait for a fresh exit key, not a repeat of the key that failed.
    while(pmMainLoop()){
        swiWaitForVBlank();
        scanKeys();
        if(!pmMainLoop())break;
        const unsigned k=keysDown();
        if(k&(KEY_B|KEY_START))break;
        if(k&KEY_SELECT)toggleScreens();
    }
    return "";
}

string browseForFile (const vector<string>& extensionList, uint32_t capacity, bool tentative, bool autoWrite, b2se::QuickChoice* quick) {
    if(quick){
        *quick=b2se::QuickChoice::None;
        if(!autoWrite)return "";
    }
    unsigned selectionKeys=0;
	int pressed = 0;
    bool selectionArmed = false; // The menu press may still be held on entry.
	const int rows=autoWrite?13:ENTRIES_PER_SCREEN;
    int screenOffset = 0;
	int fileOffset = 0;
	vector<DirEntry> dirContents;

	if(int error=getDirectoryContents(dirContents,extensionList))return cancelDirectoryError(error,true);
	showDirectoryContents (dirContents, screenOffset, capacity, tentative, autoWrite, quick!=nullptr);

	while (true) {
		// Clear old cursors
		for (int i = ENTRIES_START_ROW; i < rows + ENTRIES_START_ROW; i++) {
			iprintf ("\x1b[%d;0H ", i);
		}
		// Show cursor
		iprintf ("\x1b[%d;0H*", fileOffset - screenOffset + ENTRIES_START_ROW);

		//iconTitleUpdate (dirContents.at(fileOffset).isDirectory, dirContents.at(fileOffset).name);

		// Power saving loop. Only poll the keys once per frame and sleep the CPU if there is nothing else to do
		do {
			scanKeys();
			const unsigned held = keysHeld();
            const unsigned down = keysDown();
            const unsigned repeat = keysDownRepeat();
            // Keep repeats for navigation. A requires a release and a new
            // edge, including after opening a directory or moving with A held.
            const unsigned conflict = KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT |
                                      KEY_B | KEY_START | KEY_SELECT;
            pressed = repeat & ~KEY_A;
            const unsigned active = held | down | repeat;
            // Sample the chord once. A third key must never count as consent.
            if (selectionArmed && (down & KEY_A) && !(active & conflict) &&
                (!autoWrite || ((held & KEY_A) && !(active & ~(KEY_A | KEY_L))))) {
                selectionKeys=held;
                pressed |= KEY_A;
            }
            if(quick){
                // Movement or ambiguous input invalidates even a held L.
                if(!active)selectionArmed=true;
                else if(active!=KEY_L)selectionArmed=false;
            }
            else if (active & KEY_A) selectionArmed = false;
            else if (!(active & KEY_L)) selectionArmed = true;
			swiWaitForVBlank();
		} while (!pressed && pmMainLoop());
        if(!pmMainLoop())return "";
        if(keysDown() & KEY_SELECT){toggleScreens();continue;}

		if (dirContents.empty()) { if (pressed & (KEY_START | KEY_B)) return ""; continue; }
        if (pressed & KEY_UP) 		fileOffset -= 1;
		if (pressed & KEY_DOWN) 	fileOffset += 1;
		if (pressed & KEY_LEFT) 	fileOffset -= ENTRY_PAGE_LENGTH;
		if (pressed & KEY_RIGHT)	fileOffset += ENTRY_PAGE_LENGTH;

		if (fileOffset < 0) 	fileOffset = dirContents.size() - 1;		// Wrap around to bottom of list
		if (fileOffset > ((int)dirContents.size() - 1))		fileOffset = 0;		// Wrap around to top of list

		// Scroll screen if needed
		if (fileOffset < screenOffset) 	{
			screenOffset = fileOffset;
			showDirectoryContents (dirContents, screenOffset, capacity, tentative, autoWrite, quick!=nullptr);
		}
		if (fileOffset > screenOffset + rows - 1) {
			screenOffset = fileOffset - rows + 1;
			showDirectoryContents (dirContents, screenOffset, capacity, tentative, autoWrite, quick!=nullptr);
		}

		if (pressed & KEY_START) return "";
        if (dirContents.empty()) { if (pressed & KEY_B) return ""; continue; }

        if (pressed & KEY_A) {
			DirEntry* entry = &dirContents.at(fileOffset);
			if (entry->isDirectory) {
				iprintf(tr("Открываю папку\n","Opening folder\n"));
				// Enter selected directory
				if(chdir(entry->name.c_str())!=0)return cancelDirectoryError(errno);
				if(int error=getDirectoryContents(dirContents,extensionList))return cancelDirectoryError(error,true);
				screenOffset = 0;
				fileOffset = 0;
				showDirectoryContents (dirContents, screenOffset, capacity, tentative, autoWrite, quick!=nullptr);
			} else {
				if(quick && !(selectionKeys & KEY_L)){
                    // Stay in the picker. No path, session, NOR or SAVE access.
                    iprintf("\x1b[18;0H                               \x1b[18;0H%s",tr("СТОП: нет резервной копии","STOP: backup unavailable"));
                    continue;
                }
                if(autoWrite&&!b2se::confirmedFile(selectionKeys&KEY_L,pressed&KEY_A,
                    pressed&(KEY_UP|KEY_DOWN|KEY_LEFT|KEY_RIGHT|KEY_B)))continue;
                // Clear the screen
                iprintf ("\x1b[2J");
				// Return the chosen file
				char cwd[PATH_MAX];
                if(!getcwd(cwd,sizeof(cwd)))return "";
                std::string p=cwd; if(p.back()!='/')p+='/';
                if(quick)*quick=b2se::QuickChoice::Direct;
                return p+entry->name;
			}
		}

		if (pressed & KEY_B) {
			// Go up a directory
			if(chdir("..")!=0)return cancelDirectoryError(errno);
			if(int error=getDirectoryContents(dirContents,extensionList))return cancelDirectoryError(error,true);
			screenOffset = 0;
			fileOffset = 0;
			showDirectoryContents (dirContents, screenOffset, capacity, tentative, autoWrite, quick!=nullptr);
		}
	}
}
