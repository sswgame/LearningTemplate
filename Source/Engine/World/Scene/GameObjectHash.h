/**
 * @file GameObjectHash.h
 * @brief 씬의 상태 해시입니다 — 두 프로세스의 상태가 같은지, 다르면 어느 오브젝트가 다른지 가릅니다. 틱별 이력은 `StateHashHistorySubsystem` 이 듭니다.
 * @details 해시는 이름이 있는 오브젝트마다 (이름, 활성, 컴포넌트마다 `Component::hashCombineState` 가 접은 상태)를 오브젝트 해시로 만들고 (이름, 해시) 정수 순으로 접습니다.
 *          트랜스폼(`SceneComponent`) · 속도(강체 · 캐릭터 컨트롤러 · 내비 에이전트) · 난수 상태는 그 컴포넌트가 넣는다 — 새 시뮬레이션 상태는 컴포넌트가 재정의해 더한다.
 *          실수는 `Hasher` 가 -0.0 · NaN 을 정규화해 접는다. 같은 씬을 같은 입력으로 돌린 두 프로세스는 같은 틱에 같은 값을 냅니다.
 *          오브젝트 ID 는 넣지 않습니다(프로세스마다 다를 수 있다). 비용은 프로파일 구간 `GT.StateHash.collect` 와 카운터 `GT.StateHash.objects` 로 잰다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class SceneIterationKey;

    /** @brief 오브젝트 하나의 해시입니다(이름 + 활성 + 컴포넌트 상태). 어긋난 틱에서 어느 오브젝트가 다른지 짚는 데 씁니다. */
    REFLECT( DevReflect )
    struct SW_API GameObjectHash
    {
        REFLECT_BODY( DevReflect );
        string _name{};
        uint64 _hash{ 0 };

        // 씬 상태 해시 계산입니다.
        /** @brief `collectObjects` 의 (이름, 오브젝트 해시)를 그 순서로 접은 해시입니다. 오브젝트가 없으면 빈 해시 값입니다. */
        static uint64 compute( const SceneIterationKey& key, const GameObjectManager& manager );
        /** @brief 이름 있는 오브젝트마다 해시 하나를 (이름, 해시) 순으로 채웁니다. `compute` 가 이 목록을 접습니다. */
        static void collectObjects( const SceneIterationKey& key, const GameObjectManager& manager, vector<GameObjectHash>& outListObject );
        /** @brief 한 줄에 하나(`<16자리 16진 해시> <이름>`)로 씁니다. 이름은 줄 끝까지입니다. */
        static void writeObjectReport( const vector<GameObjectHash>& listObject, string& outText );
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
        /**
         * @brief 두 목록에서 (이름, 해시) 짝이 한쪽에만 있는 오브젝트의 이름을 이름 순으로 중복 없이 채웁니다. 이름이 같은 오브젝트가 여럿이면 개수까지 견줍니다.
         * @return 하나라도 다르면 true
         */
        [[nodiscard]] static bool tryGetDifferingObjects( const vector<GameObjectHash>& listLeft, const vector<GameObjectHash>& listRight, vector<string>& outListName );

        /** @brief `collectObjects` 목록을 그 순서로 접은 해시입니다(`compute` 와 같은 값). 목록을 이미 모은 쪽이 씬을 다시 훑지 않게 한다. */
        static uint64 fold( const vector<GameObjectHash>& listObject );
        /** @brief 요약 항목 하나의 바이트 수입니다(이름 해시 u32 + 오브젝트 해시의 아래 32 비트). */
        static constexpr size_t kDigestEntryBytes = 8;
        /**
         * @brief 목록을 이름 없는 요약(항목마다 `kDigestEntryBytes`)으로 @p outBytes 끝에 붙입니다. 리플레이 기록이 틱마다 실어 재생이 갈린 오브젝트를 짚게 한다.
         * @details 이름 글 대신 이름 해시를 싣는다(오브젝트 78 개면 틱당 약 620 바이트). 이름은 짚을 때 재생 쪽 목록에서 되찾는다.
         */
        static void appendDigest( const vector<GameObjectHash>& listObject, vector<uint8>& outBytes );
        /**
         * @brief 요약 @p digest(`appendDigest`)와 @p listObject 를 견주어 한쪽에만 있는 오브젝트 이름을 채웁니다(`tryGetDifferingObjects`).
         * @details 요약에만 있는 오브젝트는 이름을 모르므로 `#<이름 해시 8자리 16진>` 으로 적는다.
         * @return 요약 길이가 항목 크기의 배수가 아니면 false 이고 목록을 비운다.
         */
        [[nodiscard]] static bool tryGetDifferingFromDigest( const vector<uint8>& digest, const vector<GameObjectHash>& listObject, vector<string>& outListName );

    private:
        /** @brief `writeObjectReport` 의 글을 되읽습니다. 형식이 다른 줄이 하나라도 있으면 목록을 비우고 false 입니다(다른 글을 오브젝트 목록으로 받지 않는다). */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool parseObjectReport( string_view text, vector<GameObjectHash>& outListObject );
    };
} // namespace sw
