#include "pch.h"

#include "Engine/Diagnostics/Telemetry/CrashReportManifest.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 매니페스트에 적는 상태 이름 — 첫 글자를 소문자로 바꾼 열거자 이름입니다. 보고 프로세스는 레지스트리가 없어 `ENUMERATOR( Text )` 를 못 읽는다. */
        string makeStateName( CrashReportState state )
        {
            string name{ kArrEnumeratorName<CrashReportState>[state] };
            name[0] = CharUtil::toLower( name[0] );
            return name;
        }
    } // namespace

    optional<CrashReportManifest> CrashReportManifest::load( const AbsolutePath& reportFolder )
    {
        // 다른 프로세스의 보관 개수 정리가 목록을 읽은 뒤에 묶음을 지울 수 있다 — 없는 것은 오류가 아니다. 상한을 넘는 파일은 읽기가 오류로 남기고 깨진 묶음으로 건너뛴다.
        const AbsolutePath path = reportFolder.join( kFileName );
        string             text;
        if ( FileUtil::readOptionalTextFile( path, text, kMaxTextFileBytes ) != ReadResult::Read || text.empty() )
            return nullopt;
        const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() }; // 보고 프로세스는 엔진 없이 돈다
        vector<string>                  listIgnoredKey;
        auto [manifest, bRead] = JSONFields::readExternalText<CrashReportManifest>( text, path.str(), listIgnoredKey );
        return bRead ? optional<CrashReportManifest>{ std::move( manifest ) } : nullopt;
    }

    bool CrashReportManifest::save( const AbsolutePath& reportFolder ) const
    {
        const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() };
        return JSONSerializer::saveToFile( reportFolder.join( kFileName ), this, *StaticType(), SerializeWriteParams().withIndent( 2 ) );
    }

    expected<string> CrashReportManifest::toText() const
    {
        const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportManifest>() };
        return JSONSerializer::serialize( this, *StaticType() );
    }

    optional<vector<CrashReportFileEntry>> CrashReportManifest::readFileEntries( string_view sourceName ) const
    {
        vector<CrashReportFileEntry>    listFile;
        vector<string>                  listIgnoredKey;
        const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<CrashReportFileEntry>() };
        if ( _files._text.empty() == false && JSONFields::readExternalListText( _files._text, sourceName, listFile, listIgnoredKey ) == false )
            return nullopt;
        return listFile;
    }

    CrashReportState CrashReportManifest::getState() const
    {
        CrashReportState state = CrashReportState::Local;
        (void)EnumRange<CrashReportState>::tryGetEnumIf( [this]( CrashReportState value )
        { return _state == makeStateName( value ); }, state );
        return state;
    }

    void CrashReportManifest::setState( CrashReportState state )
    {
        _state = makeStateName( state );
    }
} // namespace sw
