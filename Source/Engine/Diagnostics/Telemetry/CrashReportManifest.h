/**
 * @file CrashReportManifest.h
 * @brief 크래시 보고 묶음 하나의 매니페스트(`manifest.json`)와 그 상태입니다. 읽기 · 쓰기 · 상태 글은 모두 이 형식이 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/JSON/RawJSONText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;

    /** @brief 묶음 하나의 상태(매니페스트의 `state`)입니다. */
    ENUM()
    enum class CrashReportState : uint8
    {
        Local = 0,        ///< 보내지 않는다
        AwaitingDecision, ///< 플레이어의 답을 기다린다
        Queued,           ///< 보낼 줄 — 보고 프로세스가 올린다
        Sent,             ///< 받는 쪽이 받았다
        Declined,         ///< 플레이어가 보내지 않기로 했다
        Count,            ///< 값이 아니다 — 열거자 수
    };

    /** @brief 매니페스트 `files` 의 원소 하나입니다. */
    REFLECT()
    struct CrashReportFileEntry
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "name" )
        string _name;
        PROPERTY( Name = "bytes" )
        uint64 _bytes{ 0 };
    };

    /**
     * @brief 묶음의 매니페스트(`manifest.json`)입니다. 파이썬 도구도 같은 키로 읽고 쓴다(`CrashReportManifestKey`).
     * @details 보고 프로세스는 엔진 없이 읽으므로(`ScopedStartupTypeRegistry`) 칸은 내장 형식뿐이다. 객체 · 배열 칸은 원문(`RawJSONText`)이고, 모르는 상태 이름은 Local 로 본다.
     */
    REFLECT()
    struct SW_API CrashReportManifest
    {
        REFLECT_BODY();

        static constexpr const utf8* kFileName         = "manifest.json";
        static constexpr uint64      kMaxTextFileBytes = uint64{ 1024 } * 1024u; ///< 묶음의 글 파일(컨텍스트 · 빵부스러기 · 매니페스트) 읽기 상한(지난 실행이 쓴 디스크 글이다)

        PROPERTY( Name = "schema" )
        uint32 _schema{ 1 };
        PROPERTY( Required, Name = "session" )
        string _session;
        PROPERTY( Required, Name = "crashTime" )
        uint64 _crashTime{ 0 }; ///< 크래시 파일 시각(초)
        PROPERTY( Name = "bundledBy" )
        string _bundledBy; ///< 묶은 실행의 세션
        PROPERTY( Name = "context" )
        RawJSONText _context; ///< 컨텍스트 파일의 `키 : 값` 줄
        PROPERTY( Name = "reason" )
        string _reason;
        PROPERTY( Name = "buildID" )
        string _buildID;
        PROPERTY( Name = "build" )
        string _build;
        PROPERTY( Name = "platform" )
        string _platform;
        PROPERTY( Name = "rhi" )
        string _rhi;
        PROPERTY( Name = "gpu" )
        string _gpu;
        PROPERTY( Name = "system" )
        RawJSONText _system; ///< 묶은 기계의 사양
        PROPERTY( Name = "files" )
        RawJSONText _files; ///< 묶은 파일(`CrashReportFileEntry` 배열)
        PROPERTY( Name = "breadcrumbCount" )
        uint32 _breadcrumbCount{ 0 };
        PROPERTY( Required, Name = "attempts" )
        uint32 _attempts{ 0 };
        PROPERTY( Name = "state" )
        string _state; ///< 상태 이름 — `getState` · `setState` 로 읽고 쓴다

        /**
         * @brief 묶음 폴더 @p reportFolder 의 매니페스트를 읽습니다. 없으면(다른 프로세스가 지운 묶음) 조용히, 깨졌으면 칸 읽기가 오류로 알리고 비어 있습니다.
         * @details 묶음은 다른 판의 실행이 남겼을 수 있다. 모르는 키 하나로 크래시 보고를 잃지 않게 바깥 문서로 읽는다. 상태를 바꿔 다시 쓰면 그 키는 빠진다.
         */
        [[nodiscard]] static optional<CrashReportManifest> load( const AbsolutePath& reportFolder );
        /** @brief 묶음 폴더 @p reportFolder 에 씁니다. */
        [[nodiscard]] bool save( const AbsolutePath& reportFolder ) const;
        /** @brief 올릴 매니페스트의 한 줄 글입니다. */
        [[nodiscard]] expected<string> toText() const;
        /** @brief 적힌 파일들입니다. `files` 를 적지 않았으면 빈 목록, 읽지 못하면 비어 있습니다(읽기가 알린다). 모르는 키는 `load` 처럼 넘긴다. */
        [[nodiscard]] optional<vector<CrashReportFileEntry>> readFileEntries( string_view sourceName ) const;

        /** @brief 상태입니다. 모르는 이름이면 Local 이다(보내지 않는 쪽이 안전하다). */
        CrashReportState getState() const;
        void             setState( CrashReportState state );
        /** @brief 매니페스트에 적는 상태 이름입니다. */
        static const utf8* toString( CrashReportState state );
    };
} // namespace sw
