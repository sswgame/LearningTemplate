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

namespace sw
{
    class GameObjectManager;
    class SceneIterationKey;

    /** @brief 오브젝트 하나의 해시입니다(이름 + 활성 + 컴포넌트 상태). 어긋난 틱에서 어느 오브젝트가 다른지 짚는 데 씁니다. */
    struct SW_API GameObjectHash
    {
        string _name{};
        uint64 _hash{ 0 };

        // 씬 상태 해시 계산입니다.
        /** @brief `collectObjects` 의 (이름, 오브젝트 해시)를 그 순서로 접은 해시입니다. 오브젝트가 없으면 빈 해시 값입니다. */
        static uint64 compute( const SceneIterationKey& key, const GameObjectManager& manager );
        /** @brief 이름 있는 오브젝트마다 해시 하나를 (이름, 해시) 순으로 채웁니다. `compute` 가 이 목록을 접습니다. */
        static void collectObjects( const SceneIterationKey& key, const GameObjectManager& manager, vector<GameObjectHash>& outListObject );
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
    };
} // namespace sw
