#include "pch.h"

#include "Engine/UserSettings/ControlGroupMemoryLimit.h"

#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    optional<uint64> ControlGroupMemoryLimit::findSmallestLimit( string_view procSelfText, const ReadFileFunction& readFile )
    {
        bool        bVersion1 = false;
        bool        bVersion2 = false;
        string_view group;
        StringUtil::forEachLine( procSelfText, [&bVersion1, &bVersion2, &group]( string_view line )
        {
            string_view hierarchyID;
            string_view rest;
            string_view controllerList;
            string_view path;
            if ( StringUtil::trySplitOnce( line, ':', hierarchyID, rest ) == false || StringUtil::trySplitOnce( rest, ':', controllerList, path ) == false )
                return true;
            if ( controllerList.empty() )
            {
                bVersion2 = bVersion2 || hierarchyID == "0";
                group     = hierarchyID == "0" ? path : group;
                return true;
            }
            bool bMemory = false;
            StringUtil::forEachToken( controllerList, ",", [&bMemory]( string_view controller )
            { bMemory = bMemory || controller == "memory"; } );
            if ( bMemory )
            {
                bVersion1 = true;
                group     = path;
            }
            return bMemory == false; // v1 줄을 찾으면 뒤의 v2 줄을 보지 않는다
        } );
        if ( bVersion1 == false && bVersion2 == false )
            return nullopt;

        const string_view mount    = bVersion1 ? "/sys/fs/cgroup/memory" : "/sys/fs/cgroup";
        const string_view fileName = bVersion1 ? "memory.limit_in_bytes" : "memory.max";
        optional<uint64>  smallest;
        const auto        readAt = [&]( string_view folder )
        {
            string filePath( mount );
            if ( folder.empty() == false )
            {
                filePath += '/';
                filePath += folder;
            }
            filePath += '/';
            filePath += fileName;
            string text;
            int64  bytes = 0;
            if ( readFile( filePath, text ) == false || StringUtil::parseInt64( StringUtil::trim( text ), bytes ) == false || bytes <= 0 ) // `max` 는 수가 아니다
                return;
            if ( smallest.has_value() == false || static_cast<uint64>( bytes ) < *smallest )
                smallest = static_cast<uint64>( bytes );
        };
        const string_view relative = StringUtil::trim( group, "/" );
        if ( relative.empty() == false )
        {
            readAt( relative );
            PathRules::forEachAncestorFolder( relative, readAt );
        }
        readAt( {} );
        return smallest;
    }
} // namespace sw
