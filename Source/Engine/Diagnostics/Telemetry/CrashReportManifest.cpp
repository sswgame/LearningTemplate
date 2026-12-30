#include "pch.h"

#include "Engine/Diagnostics/Telemetry/CrashReportManifest.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

namespace sw
{
    namespace
    {
        // 열거자 순서의 이름 표 — 항목 수가 열거자 수와 다르면 컴파일이 멈춘다. 리플렉션 `ENUM()` 이름(PascalCase)이 아니라 매니페스트에 저장된 글이다.
        constexpr auto kArrStateName = EnumArray<CrashReportState, const utf8*>::makeKeyed( {
            {           CrashReportState::Local,            "local"},
            {CrashReportState::AwaitingDecision, "awaitingDecision"},
            {          CrashReportState::Queued,           "queued"},
            {            CrashReportState::Sent,             "sent"},
            {        CrashReportState::Declined,         "declined"},
        } );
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
        { return StringUtil::equals( _state, kArrStateName[value] ); }, state );
        return state;
    }

    void CrashReportManifest::setState( CrashReportState state )
    {
        _state = toString( state );
    }

    const utf8* CrashReportManifest::toString( CrashReportState state )
    {
        return kArrStateName[state];
    }
} // namespace sw
