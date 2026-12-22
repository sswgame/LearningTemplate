#include "pch.h"

#include "Engine/System/Module/ModuleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ModuleCatalogInternal
        {
            static constexpr size_t kModuleFieldCount = 10; ///< `module` 줄의 칸 수(태그 포함). 순서는 `resolve_modules.py` 머리말

            /** @brief @p text 를 @p separator 로 나눕니다(빈 칸도 남긴다). */
            static vector<string_view> splitColumns( string_view text, utf8 separator )
            {
                vector<string_view> listField;
                for ( size_t begin = 0;; )
                {
                    const size_t end = text.find( separator, begin );
                    listField.push_back( text.substr( begin, end == string_view::npos ? string_view::npos : end - begin ) );
                    if ( end == string_view::npos )
                        return listField;
                    begin = end + 1;
                }
            }

            /** @brief `module` 줄의 칸을 모듈로 옮깁니다. 값이 틀리면 false 입니다. */
            [[nodiscard]] static bool readModule( const vector<string_view>& listField, ModuleManifest& outManifest )
            {
                if ( listField.size() != kModuleFieldCount || listField[1].empty() )
                    return false;
                const optional<ModuleKind> kind     = tryParseEnum<ModuleKind>( listField[2] );
                const bool                 bDefault = listField[4] == "1";
                const bool                 bNoEntry = listField[5] == "-";
                const bool                 bEntryOn = listField[5] == "1";
                const bool                 bEntry   = bEntryOn || listField[5] == "0";
                const bool                 bFlags   = ( bDefault || listField[4] == "0" ) && ( bNoEntry || bEntry );
                if ( kind.has_value() == false || bFlags == false )
                    return false;
                if ( ModuleVersion::parse( listField[3], outManifest._version ) == false )
                    return false;
                outManifest._name              = string( listField[1] );
                outManifest._kind              = *kind;
                outManifest._bEnabledByDefault = bDefault;
                outManifest._bHasOverride      = bEntry;
                outManifest._bOverrideEnabled  = bEntryOn;
                if ( listField[6].empty() == false )
                {
                    for ( const string_view dependency : splitColumns( listField[6], ',' ) )
                    {
                        outManifest._listDependency.push_back( string( dependency ) );
                    }
                }
                outManifest._clientOffReason = string( listField[7] );
                outManifest._serverOffReason = string( listField[8] );
                outManifest._description     = string( listField[9] );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ModuleVersion::parse( string_view text, ModuleVersion& outVersion )
    {
        uint64      arrPart[3]{};
        string_view rest = text;
        for ( size_t partIndex = 0; partIndex < 3; ++partIndex )
        {
            if ( partIndex > 0 )
            {
                if ( rest.empty() || rest.front() != '.' )
                    return false;
                rest.remove_prefix( 1 );
            }
            if ( StringUtil::parseDecimalPrefix( rest, arrPart[partIndex], rest, kMaxPart ) == false )
                return false;
        }
        if ( rest.empty() == false )
            return false;
        outVersion._major = static_cast<uint32>( arrPart[0] );
        outVersion._minor = static_cast<uint32>( arrPart[1] );
        outVersion._patch = static_cast<uint32>( arrPart[2] );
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
        return VectorUtil::contains( _listLoadOrder, name );
    }

    void ModuleResolution::keepOnly( const ModuleCatalog& catalog, string_view moduleName )
    {
        // 의존이 먼저인 순서라 거꾸로 훑으면, 남길 모듈의 의존은 늘 아직 보지 않은 쪽에 있다.
        vector<string> listNeeded{ string( moduleName ) };
        vector<string> listKept;
        for ( auto it = _listLoadOrder.rbegin(); it != _listLoadOrder.rend(); ++it )
        {
            const ModuleManifest* const pManifest = catalog.findManifest( *it );
            if ( pManifest == nullptr || VectorUtil::contains( listNeeded, *it ) == false )
                continue;
            listKept.push_back( *it );
            for ( const string& dependency : pManifest->_listDependency )
            {
                listNeeded.push_back( dependency );
            }
        }
        std::reverse( listKept.begin(), listKept.end() );
        _listLoadOrder = std::move( listKept );
    }

    void ModuleResolution::collectLoadOrderOfKind( const ModuleCatalog& catalog, ModuleKind kind, vector<const ModuleManifest*>& outListManifest ) const
    {
        outListManifest.clear();
        for ( const string& moduleName : _listLoadOrder )
        {
            const ModuleManifest* const pManifest = catalog.findManifest( moduleName );
            if ( pManifest != nullptr && pManifest->_kind == kind )
                outListManifest.push_back( pManifest );
        }
    }
} // namespace sw

namespace sw
{
    AbsolutePath ModuleCatalog::findTablePath()
    {
        return ProcessRoots::get()._binary.join( config::kFileModuleTable );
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
            const vector<string_view> listField = ModuleCatalogInternal::splitColumns( line, '\t' );
            const string_view         tag       = listField[0];
            if ( tag == "source" || tag == "game" )
                continue;
            if ( tag == "resolve" )
            {
                for ( size_t index = 1; index < listField.size(); ++index )
                {
                    _listPreviewCommand.push_back( string( listField[index] ) );
                }
                continue;
            }
            ModuleManifest manifest;
            if ( tag != "module" || ModuleCatalogInternal::readModule( listField, manifest ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a module table line cannot be read - configure the build again", string( line ) }.appendDetail( " in " ).appendDetail( sourcePath ) );
            expected<void> added = addManifest( std::move( manifest ) );
            if ( added.has_value() == false )
                return added;
        }
        return {};
    }

    expected<void> ModuleCatalog::loadTable( const AbsolutePath& tablePath )
    {
        string text;
        if ( FileUtil::readTextFile( tablePath, text ).has_value() == false )
            return unexpected( Error{ ErrorKind::NotFound, "the module table cannot be read - configure the build again", tablePath.str() } );
        return parseTable( text, tablePath.str() );
    }

    void ModuleCatalog::select( uint8 targetMask, ModuleResolution& outResolution ) const
    {
        const bool bServerHost = ( targetMask & static_cast<uint8>( ModuleTarget::Client ) ) == 0;
        outResolution          = ModuleResolution{};
        for ( const ModuleManifest& manifest : _listManifest )
        {
            const string& offReason = bServerHost ? manifest._serverOffReason : manifest._clientOffReason;
            if ( offReason.empty() )
                outResolution._listLoadOrder.push_back( manifest._name );
            else
                outResolution._listInactive.push_back( ModuleInactiveEntry{ manifest._name, offReason } );
        }
        VectorUtil::sort( outResolution._listInactive, []( const ModuleInactiveEntry& lhs, const ModuleInactiveEntry& rhs )
        { return lhs._name < rhs._name; } );
    }

    expected<void> ModuleCatalog::addManifest( ModuleManifest manifest )
    {
        if ( findManifest( manifest._name ) != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a module is declared twice", manifest._name } );
        _listManifest.push_back( std::move( manifest ) );
        return {};
    }

    const ModuleManifest* ModuleCatalog::findManifest( string_view name ) const
    {
        return VectorUtil::findBy<&ModuleManifest::_name>( _listManifest, name );
    }

    expected<void> ModuleCatalog::addProgramModule( const ProgramModule& program, ModuleResolution& inoutResolution )
    {
        ModuleManifest manifest;
        manifest._name = program._pName;
        manifest._kind = ModuleKind::Kit; // 게임 호스트 루프가 키트와 같은 길(타입 등록 · 의존 import 대조)로 올린다
        for ( const utf8* pDependency : program._listDependency )
        {
            if ( inoutResolution.isActive( pDependency ) == false )
            {
                const ModuleInactiveEntry* const pInactive = VectorUtil::findBy<&ModuleInactiveEntry::_name>( inoutResolution._listInactive, string_view{ pDependency } );
                return unexpected( Error{ ErrorKind::NotFound, "a program module depends on a module that is off", pDependency }
                                       .appendDetail( " (" )
                                       .appendDetail( pInactive != nullptr ? string_view{ pInactive->_reason } : string_view{ "not in the module catalog" } )
                                       .appendDetail( ")" ) );
            }
            manifest._listDependency.push_back( string( pDependency ) );
        }
        expected<void> added = addManifest( std::move( manifest ) );
        if ( added.has_value() == false )
            return added;
        // 이 모듈에 기대는 모듈이 없어 순서 끝에 두면 의존 순서가 지켜진다.
        inoutResolution._listLoadOrder.push_back( string( program._pName ) );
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
