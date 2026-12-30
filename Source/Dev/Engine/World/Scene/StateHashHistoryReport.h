/**
 * @file StateHashHistoryReport.h
 * @brief 상태 해시 이력(`StateHashHistorySubsystem`)의 줄을 이름으로 읽고 개발 명령의 답 글로 쓰고 되읽습니다.
 * @details 개발 명령 `state.hash` · `state.hashes` · `state.hashline` · `state.hashnames` 가 쓰고 에디터 Sync 탭이 읽는다. EngineDev 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct StateHashSample;

    class StateHashHistorySubsystem;

    /**
     * @struct StateHashHistoryReport
     * @brief 파일 머리말 참고(전부 static). 줄 이름은 `StateHashHistorySubsystem::kSceneChannelName`(씬 줄)이거나 키트가 등록한 이름이다.
     */
    struct SW_DEV_ENGINE_API StateHashHistoryReport
    {
        /** @brief 한 줄 판의 머리입니다. 자식 프로세스의 로그 줄에서 이 머리를 찾아 이력을 거둡니다(에디터 Sync 탭의 클라이언트 원천). */
        static constexpr const utf8* kReportLinePrefix = "State hash history:";
        /**
         * @brief 한 줄 판에 실을 수 있는 샘플 수의 상한입니다. 샘플 하나는 가장 길 때 `<20자리 틱>:<16자리 해시>,` 로 38 바이트라 머리와 합쳐 `DebugReplyLine::kMaxBytes` 안에 든다.
         *          `state.hashline` 은 이보다 많이 묻으면 거절하고, Sync 탭은 이 수만큼 묻는다.
         */
        static constexpr uint32 kMaxReportLineSamples = 90;

        /** @brief 이름 붙은 줄의 이름을 등록 순서로 채웁니다(풀린 줄도 이력이 남아 있으면 든다). */
        static void collectChannelNames( const StateHashHistorySubsystem& history, vector<string>& outListName );
        /** @brief 줄 @p name 이 있으면 true 입니다. */
        [[nodiscard]] static bool hasChannel( const StateHashHistorySubsystem& history, string_view name );
        /** @brief 줄 @p name 의 가장 최근 샘플입니다. 줄이 없거나 비었으면 false 입니다. */
        [[nodiscard]] static bool tryGetLatest( const StateHashHistorySubsystem& history, string_view name, StateHashSample& outSample );
        /** @brief 줄 @p name 에서 @p fromTick 이후(포함)의 샘플을 틱 순으로 최대 @p count 개 채웁니다. 줄이 없으면 비웁니다. 개수는 명령 인자(u64)를 그대로 받는다(좁히면 2^32 이 0 개로 감겨 빈 답이 된다). */
        static void collect( const StateHashHistorySubsystem& history, string_view name, uint64 fromTick, uint64 count, vector<StateHashSample>& outListSample );

        /** @brief 샘플을 한 줄에 하나(`<tick> <16자리 16진 해시>`)로 씁니다. */
        static void writeReport( const vector<StateHashSample>& listSample, string& outText );
        /** @brief 샘플을 한 줄(`kReportLinePrefix <tick>:<16자리 16진 해시>,…`)로 씁니다. 표준 입력 명령의 답이 로그 한 줄로 나가는 길(멀티 프로세스 재생)에 쓴다. */
        [[nodiscard]] static bool writeReportLine( const vector<StateHashSample>& listSample, string& outText );
        /**
         * @brief @p line 에서 `kReportLinePrefix` 를 찾아 뒤의 샘플을 읽습니다. 머리가 없으면 false 이고, 머리 뒤 첫 덩이의 항목이 하나라도 형식이 다르거나 줄이 `DebugReplyLine::kMaxBytes` 를 넘으면 목록을 비우고 false 입니다.
         * @details 샘플이 없으면 머리 뒤가 `-` 다(빈 이력도 답이다).
         */
        [[nodiscard]] static bool tryParseReportLine( string_view line, vector<StateHashSample>& outListSample );
    };
} // namespace sw
