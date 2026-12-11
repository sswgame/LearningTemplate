#include "pch.h"

#include "Core/Process/ControlGroup.h"

#include "Core/Math/MathUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct ControlGroupInternal
        {
            /** @brief 한 컨트롤러의 그룹 자리입니다. */
            struct Location
            {
                string_view _mount;              ///< 마운트 뿌리 폴더
                string_view _group;              ///< `/proc/self/cgroup` 에 적힌 그룹 경로
                bool        _bVersion1{ false }; ///< v1 줄에서 찾았다
            };

            /** @brief @p procSelfText 에서 컨트롤러 @p controller 의 v1 줄을 먼저, 없으면 v2 `0::` 줄을 찾습니다. 둘 다 없으면 비어 있다. */
            static optional<Location> findLocation( string_view procSelfText, string_view controller, string_view versionOneMount )
            {
                bool        bVersion1 = false;
                bool        bVersion2 = false;
                string_view group;
                StringUtil::forEachLine( procSelfText, [&bVersion1, &bVersion2, &group, controller]( string_view line )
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
                    bool bFound = false;
                    StringUtil::forEachToken( controllerList, ",", [&bFound, controller]( string_view name )
                    { bFound = bFound || name == controller; } );
                    if ( bFound )
                    {
                        bVersion1 = true;
                        group     = path;
                    }
                    return bFound == false; // v1 줄을 찾으면 뒤의 v2 줄을 보지 않는다
                } );
                if ( bVersion1 == false && bVersion2 == false )
                    return nullopt;
                return Location{ bVersion1 ? versionOneMount : string_view( "/sys/fs/cgroup" ), group, bVersion1 };
            }

            /** @brief 제 그룹부터 마운트 뿌리까지 폴더 경로마다 @p visit( const string& folderPath ) 를 부릅니다(부모 그룹의 한도도 이 프로세스에 걸린다). */
            template <typename TVisit>
            static void forEachFolderUpward( const Location& location, const TVisit& visit )
            {
                const auto visitAt = [&location, &visit]( string_view folder )
                {
                    string folderPath( location._mount );
                    if ( folder.empty() == false )
                    {
                        folderPath += '/';
                        folderPath += folder;
                    }
                    visit( folderPath );
                };
                const string_view relative = StringUtil::trim( location._group, "/" );
                if ( relative.empty() == false )
                {
                    visitAt( relative );
                    PathRules::forEachAncestorFolder( relative, visitAt );
                }
                visitAt( {} );
            }

            /** @brief 폴더 @p folderPath 의 파일 @p fileName 을 읽은 글입니다(앞뒤 공백을 뗀다). 못 읽으면 비어 있다. */
            static optional<string> readValue( const ControlGroup::ReadFileFunction& readFile, const string& folderPath, string_view fileName )
            {
                string filePath( folderPath );
                filePath += '/';
                filePath += fileName;
                string text;
                if ( readFile( filePath, text ) != ReadResult::Read )
                    return nullopt;
                return string( StringUtil::trim( text ) );
            }

            /** @brief 양의 정수 글이면 그 값입니다. `max` · `-1` · 0 · 수가 아닌 글은 비어 있다(제한 없음 · 깨진 값은 건너뛴다). */
            static optional<uint64> parsePositive( string_view text )
            {
                int64 value = 0;
                if ( StringUtil::parseInt64( StringUtil::trim( text ), value ) == false || value <= 0 )
                    return nullopt;
                return static_cast<uint64>( value );
            }

            /** @brief 그룹 하나의 CPU 몫을 올림한 프로세서 수입니다. 제한이 없거나 못 읽으면 비어 있다. */
            static optional<uint64> readProcessorCeiling( const ControlGroup::ReadFileFunction& readFile, const Location& location, const string& folderPath )
            {
                optional<uint64> quota;
                optional<uint64> period;
                if ( location._bVersion1 )
                {
                    const optional<string> quotaText  = readValue( readFile, folderPath, "cpu.cfs_quota_us" );
                    const optional<string> periodText = readValue( readFile, folderPath, "cpu.cfs_period_us" );
                    quota                             = quotaText.has_value() ? parsePositive( *quotaText ) : nullopt;
                    period                            = periodText.has_value() ? parsePositive( *periodText ) : nullopt;
                }
                else
                {
                    const optional<string> maxText = readValue( readFile, folderPath, "cpu.max" );
                    string_view            quotaText;
                    string_view            periodText;
                    if ( maxText.has_value() && StringUtil::trySplitOnce( *maxText, ' ', quotaText, periodText ) )
                    {
                        quota  = parsePositive( quotaText );
                        period = parsePositive( periodText );
                    }
                }
                if ( quota.has_value() == false || period.has_value() == false )
                    return nullopt;
                return *quota / *period + ( *quota % *period != 0 ? 1 : 0 );
            }
        };
    } // namespace

    optional<uint64> ControlGroup::findMemoryLimit( string_view procSelfText, const ReadFileFunction& readFile )
    {
        const optional<ControlGroupInternal::Location> location = ControlGroupInternal::findLocation( procSelfText, "memory", "/sys/fs/cgroup/memory" );
        if ( location.has_value() == false )
            return nullopt;
        const string_view fileName = location->_bVersion1 ? "memory.limit_in_bytes" : "memory.max";
        optional<uint64>  smallest;
        ControlGroupInternal::forEachFolderUpward( *location, [&]( const string& folderPath )
        {
            const optional<string> text  = ControlGroupInternal::readValue( readFile, folderPath, fileName );
            const optional<uint64> bytes = text.has_value() ? ControlGroupInternal::parsePositive( *text ) : nullopt;
            if ( bytes.has_value() && ( smallest.has_value() == false || *bytes < *smallest ) )
                smallest = bytes;
        } );
        return smallest;
    }

    optional<uint32> ControlGroup::findProcessorLimit( string_view procSelfText, const ReadFileFunction& readFile )
    {
        // shortcut: v1 마운트를 `/sys/fs/cgroup/cpu`(systemd · 도커가 `cpu,cpuacct` 에 거는 링크)로 정해 둔다. 다른 자리에 건 v1 은 못 읽어 제한 없음이 된다,
        //           그런 구성이 나오면 `/proc/self/mountinfo` 에서 마운트를 찾는다(.NET 자리).
        const optional<ControlGroupInternal::Location> location = ControlGroupInternal::findLocation( procSelfText, "cpu", "/sys/fs/cgroup/cpu" );
        if ( location.has_value() == false )
            return nullopt;
        optional<uint64> smallest;
        ControlGroupInternal::forEachFolderUpward( *location, [&]( const string& folderPath )
        {
            const optional<uint64> ceiling = ControlGroupInternal::readProcessorCeiling( readFile, *location, folderPath );
            if ( ceiling.has_value() && ( smallest.has_value() == false || *ceiling < *smallest ) )
                smallest = ceiling;
        } );
        if ( smallest.has_value() == false )
            return nullopt;
        return static_cast<uint32>( MathUtil::min( *smallest, uint64{ std::numeric_limits<uint32>::max() } ) );
    }

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
    optional<uint64> ControlGroup::readMemoryLimit()
    {
        string procSelfText;
        if ( Process::readKernelFile( "/proc/self/cgroup", procSelfText ) != ReadResult::Read )
            return nullopt;
        return findMemoryLimit( procSelfText, &Process::readKernelFile );
    }

    optional<uint32> ControlGroup::readProcessorLimit()
    {
        string procSelfText;
        if ( Process::readKernelFile( "/proc/self/cgroup", procSelfText ) != ReadResult::Read )
            return nullopt;
        return findProcessorLimit( procSelfText, &Process::readKernelFile );
    }
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_WEB )
    // 컨트롤 그룹이 없다(Windows 의 같은 자리는 `JobObjectLimit` 이다)
    optional<uint64> ControlGroup::readMemoryLimit()
    {
        return nullopt;
    }

    optional<uint32> ControlGroup::readProcessorLimit()
    {
        return nullopt;
    }
#else
    #error "Unsupported platform"
#endif
} // namespace sw
