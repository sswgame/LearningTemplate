/**
 * @file GameObjectHashReport.h
 * @brief 오브젝트별 상태 해시 목록(`GameObjectHash`)을 개발 명령의 답 글로 쓰고 되읽습니다 — 여러 줄 · 틱 · 한 줄 판입니다.
 * @details 감시 값 `Scene.StateHash`, 개발 명령 `state.objects` · `state.objectline` 이 쓰고 에디터 Sync 탭이 읽는다. EngineDev 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct GameObjectHash;

    /**
     * @struct GameObjectHashReport
     * @brief 파일 머리말 참고(전부 static).
     */
    struct SW_DEV_ENGINE_API GameObjectHashReport
    {
        /** @brief 한 줄에 하나(`<16자리 16진 해시> <이름>`)로 씁니다. 이름은 줄 끝까지입니다. */
        static void writeObjectReport( const vector<GameObjectHash>& listObject, string& outText );
        /** @brief `writeObjectReport` 의 글을 되읽습니다. 형식이 다른 줄이 하나라도 있으면 목록을 비우고 false 입니다(다른 글을 오브젝트 목록으로 받지 않는다). */
        [[nodiscard]] static bool parseObjectReport( string_view text, vector<GameObjectHash>& outListObject );
        /**
         * @brief 첫 줄에 틱(`tick <번호>`)을 단 오브젝트 목록 글을 씁니다. `state.objects` 의 답 형식이다.
         * @details 오브젝트 해시가 이력의 어느 틱에 맞는지 답이 스스로 들고 있게 한다 — 두 서버의 답이 다른 틱이면 받는 쪽이 거절한다.
         */
        static void writeTickedObjectReport( uint64 tick, const vector<GameObjectHash>& listObject, string& outText );
        /** @brief `writeTickedObjectReport` 의 글을 되읽습니다. 첫 줄이 틱이 아니거나 목록 형식이 다르면 false 이고 목록을 비웁니다. */
        [[nodiscard]] static bool parseTickedObjectReport( string_view text, uint64& outTick, vector<GameObjectHash>& outListObject );
        /** @brief 한 줄 판의 머리입니다. 표준 입력 명령(`state.objectline`)의 답이 로그 한 줄로 나가는 길에서 에디터가 이 머리를 찾아 거둡니다(Sync 탭의 클라이언트 칸). */
        static constexpr const utf8* kObjectReportLinePrefix = "State object hashes:";
        /**
         * @brief 틱을 단 오브젝트 목록을 한 줄(`kObjectReportLinePrefix <tick> <16자리 16진 해시>:<이름>,…`)로 씁니다.
         * @details 이름의 공백 · 쉼표 · ':' · '%' · 제어 문자는 `%XX`(대문자 16진)로 쓴다 — 로그 꼬리(공백 뒤)와 구분자에 섞이지 않게. 오브젝트가 없으면 목록 자리가 `-` 다.
         *          줄 길이 상한은 `DebugReplyLine::kMaxBytes` 하나다(`StateHashHistorySubsystem::writeReportLine` 도 같다). 이 줄들은 목록을 줄여 담을 수 없는 형식이라 잘림 표시 대신,
         *          넘으면 쓰는 쪽이 오류로 멈추고(`DebugReplyLine::fits`) 읽는 쪽도 넘는 줄을 거절한다.
         */
        [[nodiscard]] static bool writeObjectReportLine( uint64 tick, const vector<GameObjectHash>& listObject, string& outLine );
        /** @brief @p line 에서 `kObjectReportLinePrefix` 를 찾아 틱과 목록을 읽습니다. 머리가 없거나 항목 형식이 다르거나 `DebugReplyLine::kMaxBytes` 를 넘으면 false 이고 목록을 비웁니다. */
        [[nodiscard]] static bool tryParseObjectReportLine( string_view line, uint64& outTick, vector<GameObjectHash>& outListObject );
    };
} // namespace sw
