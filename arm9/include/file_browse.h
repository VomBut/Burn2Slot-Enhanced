/*-----------------------------------------------------------------
 Copyright (C) 2005 - 2017
	Michael "Chishm" Chisholm
	Dave "WinterMute" Murphy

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

#ifndef FILE_BROWSE_H
#define FILE_BROWSE_H

#include <string>
#include <vector>
#include <stdint.h>

namespace b2se {
// Only the QuickWrite picker produces this one-selection decision.
// Backup is not an executable choice until verified export exists.
enum class QuickChoice : uint8_t { None, Direct };
constexpr bool confirmedFile(bool shoulderHeld,bool newPress,bool navigating){
    return shoulderHeld&&newPress&&!navigating;
}
}
std::string browseForFile (const std::vector<std::string>& extensionList, uint32_t capacity=0, bool tentative=true, bool autoWrite=false, b2se::QuickChoice* quick=nullptr);



#endif //FILE_BROWSE_H
