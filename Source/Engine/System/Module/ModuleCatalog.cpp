#include "pch.h"

#include "Engine/System/Module/ModuleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "sw/config/ModuleTable.gen.h"
#include "sw/config/ScriptReadMembers/ModuleCatalog.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct ModuleCatalogInternal
        {
            static constexpr size_t kModuleFieldCount = 10; ///< `module` 줄의 칸 수(태그 포함). 순서는 `resolve_modules.py` 머리말

            /** @brief `module` 줄의 칸을 모듈로 옮깁니다. 값이 틀리면 false 입니다. */
            [[nodiscard]] static bool readModule( const vector<string_view>& fieldList, ModuleManifest& outManifest )
            {
                if ( fieldList.size() != kModuleFieldCount || fieldList[1].empty() )
                    return false;
                const optional<ModuleKind> kind     = tryParseEnum<ModuleKind>( fieldList[2] );
                const bool                 bDefault = fieldList[4] == "1";
                const bool                 bNoEntry = fieldList[5] == "-";
                const bool                 bEntryOn = fieldList[5] == "1";
                const bool                 bEntry   = bEntryOn || fieldList[5] == "0";
                const bool                 bFlags   = ( bDefault || fieldList[4] == "0" ) && ( bNoEntry || bEntry );
                if ( kind.has_value() == false || bFlags == false )
                    return false;
                if ( ModuleVersion::parse( fieldList[3], outManifest._version ) == false )
                    return false;
                outManifest._name              = string( fieldList[1] );
                outManifest._kind              = *kind;
                outManifest._bEnabledByDefault = bDefault;
                outManifest._bHasOverride      = bEntry;
                outManifest._bOverrideEnabled  = bEntryOn;
                if ( fieldList[6].empty() == false )
                {
                    for ( const string_view dependency : StringUtil::split( fieldList[6], "," ) )
                    {
                        outManifest._dependencies.push_back( string( dependency ) );
                    }
                }
                outManifest._clientOffReason = string( fieldList[7] );
                outManifest._serverOffReason = string( fieldList[8] );
                outManifest._description     = string( fieldList[9] );
                return true;
            }
        };
    } // namespace

    bool ModuleVersion::parse( string_view text, ModuleVersion& outVersion )
    {
        uint64      parts[3]{};
        string_view rest = text;
        for ( size_t partIndex = 0; partIndex < 3; ++partIndex )
        {
            if ( partIndex > 0 )
            {
                if ( rest.empty() || rest.front() != '.' )
                    return false;
                rest.remove_prefix( 1 );
            }
            if ( StringUtil::parseDecimalPrefix( rest, parts[partIndex], rest, kMaxPart ) == false )
                return false;
        }
        if ( rest.empty() == false )
            return false;
        outVersion._major = static_cast<uint32>( parts[0] );
        outVersion._minor = static_cast<uint32>( parts[1] );
        outVersion._patch = static_cast<uint32>( parts[2] );
        return true;
    }

    bool ModuleVersion::isAtLeast( const ModuleVersion& minimum ) const
    {
        if ( _major != minimum._major )
            return _major > minimum._major;
        if ( _minor != minimum._minor )
            return _minor > minimum._minor;
        return _patch >= minimum._patch;
    }

    string ModuleVersion::toString() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "%#.%#.%#", _major, _minor, _patch );
        return resultBuilder.toString();
    }

    bool ModuleResolution::isActive( string_view name ) const
    {
        return VectorUtil::contains( _loadOrders, name );
    }

    void ModuleResolution::keepOnly( const ModuleCatalog& catalog, string_view moduleName )
    {
        // 의존이 먼저인 순서라 거꾸로 훑으면, 남길 모듈의 의존은 늘 아직 보지 않은 쪽에 있다.
        vector<string> neededList{ string( moduleName ) };
        vector<string> keptList;
        for ( auto it = _loadOrders.rbegin(); it != _loadOrders.rend(); ++it )
        {
            const ModuleManifest* const pManifest = catalog.findManifest( *it );
            if ( pManifest == nullptr || VectorUtil::contains( neededList, *it ) == false )
                continue;
            keptList.push_back( *it );
            for ( const string& dependency : pManifest->_dependencies )
            {
                neededList.push_back( dependency );
            }
        }
        VectorUtil::reverse( keptList );
        _loadOrders = std::move( keptList );
    }

    void ModuleResolution::collectLoadOrderOfKind( const ModuleCatalog& catalog, ModuleKind kind, vector<const ModuleManifest*>& outManifests ) const
    {
        outManifests.clear();
        for ( const string& moduleName : _loadOrders )
        {
            const ModuleManifest* const pManifest = catalog.findManifest( moduleName );
            if ( pManifest != nullptr && pManifest->_kind == kind )
                outManifests.push_back( pManifest );
        }
    }

    string ModuleCatalog::getBuildTableText()
    {
        string text;
        for ( const utf8* const* ppLine = config::kBuildModuleTableLines; *ppLine != nullptr; ++ppLine )
        {
            text += *ppLine;
            text += '\n';
        }
        return text;
    }

    expected<void> ModuleCatalog::parseTable( string_view text, string_view sourcePath )
    {
        size_t      cursor = 0;
        string_view line;
        while ( StringUtil::takeLine( text, cursor, line ) )
        {
            if ( line.empty() == false && line.back() == '\r' )
                line.remove_suffix( 1 );
            if ( line.empty() )
                continue;
            const vector<string_view> fieldList = StringUtil::split( line, "\t" );
            const string_view         tag       = fieldList[0];
            if ( tag == "resolve" )
            {
                for ( size_t index = 1; index < fieldList.size(); ++index )
                {
                    _previewCommands.push_back( string( fieldList[index] ) );
                }
                continue;
            }
            ModuleManifest manifest;
            if ( tag != "module" || ModuleCatalogInternal::readModule( fieldList, manifest ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a module table line cannot be read - configure the build again", string( line ) }.appendDetail( " in " ).appendDetail( sourcePath ) );
            expected<void> added = addManifest( std::move( manifest ) );
            if ( added.has_value() == false )
                return added;
        }
        return {};
    }

    void ModuleCatalog::select( uint8 targetMask, ModuleResolution& outResolution ) const
    {
        const bool bServerHost = ( targetMask & static_cast<uint8>( ModuleTarget::Client ) ) == 0;
        outResolution          = ModuleResolution{};
        for ( const ModuleManifest& manifest : _manifests )
        {
            const string& offReason = bServerHost ? manifest._serverOffReason : manifest._clientOffReason;
            if ( offReason.empty() )
                outResolution._loadOrders.push_back( manifest._name );
            else
                outResolution._inactiveList.push_back( ModuleInactiveEntry{ manifest._name, offReason } );
        }
        VectorUtil::sort( outResolution._inactiveList, []( const ModuleInactiveEntry& lhs, const ModuleInactiveEntry& rhs )
        { return lhs._name < rhs._name; } );
    }

    expected<void> ModuleCatalog::addManifest( ModuleManifest manifest )
    {
        if ( findManifest( manifest._name ) != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a module is declared twice", manifest._name } );
        _manifests.push_back( std::move( manifest ) );
        return {};
    }

    const ModuleManifest* ModuleCatalog::findManifest( string_view name ) const
    {
        return VectorUtil::findBy<&ModuleManifest::_name>( _manifests, name );
    }

    expected<void> ModuleCatalog::addProgramModule( const ProgramModule& program, ModuleResolution& inoutResolution )
    {
        ModuleManifest manifest;
        manifest._name = program._pName;
        manifest._kind = ModuleKind::Kit; // 게임 호스트 루프가 키트와 같은 길(타입 등록 · 의존 import 대조)로 올린다
        for ( const utf8* pDependency : program._dependencies )
        {
            if ( inoutResolution.isActive( pDependency ) == false )
            {
                const ModuleInactiveEntry* const pInactive = VectorUtil::findBy<&ModuleInactiveEntry::_name>( inoutResolution._inactiveList, string_view{ pDependency } );
                return unexpected( Error{ ErrorKind::NotFound, "a program module depends on a module that is off", pDependency }
                                       .appendDetail( " (" )
                                       .appendDetail( pInactive != nullptr ? string_view{ pInactive->_reason } : string_view{ "not in the module catalog" } )
                                       .appendDetail( ")" ) );
            }
            manifest._dependencies.push_back( string( pDependency ) );
        }
        expected<void> added = addManifest( std::move( manifest ) );
        if ( added.has_value() == false )
            return added;
        // 이 모듈에 기대는 모듈이 없어 순서 끝에 두면 의존 순서가 지켜진다.
        inoutResolution._loadOrders.push_back( string( program._pName ) );
        inoutResolution.keepOnly( *this, program._pName );
        return {};
    }

    uint8 ModuleCatalog::getBuildTargetMask()
    {
        uint8 mask = 0;
        if constexpr ( build::kWithClientCode )
            mask |= static_cast<uint8>( ModuleTarget::Client );
        if constexpr ( build::kWithServerCode )
            mask |= static_cast<uint8>( ModuleTarget::Server );
        return mask;
    }
} // namespace sw
