/**
 * @file ZoneTracker.h
 * @brief 지역 효과의 처리 길 하나입니다 — 입력(볼륨 겹침 · 표면 디딤 · 부딪힘 · 잠김)이 이번 프레임에 안에 있는 대상과 위치 값을 알리면, 진입 · 체류 · 이탈을 가려 모듈 처리기에 넘깁니다.
 * @details 볼륨(`ZoneVolumeComponent`)과 표면 접촉(`ZoneContactComponent`)이 각자 하나씩 들지만 처리는 이 클래스 하나다 — 플레이어 · NPC · 탈것 · 물리 바디가 같은 길을 지난다.
 *          대상마다 위치 값(`ZoneSample`)과 모듈마다의 기억(`ZoneBehaviorMemory` — 주기 · 조건 전환 · 지연)을 든다. 대상 역할(들어온 개체 · 탈것 · 탑승자 · 근처)을 풀어 처리기를 부르고,
 *          처리기가 부르는 동작은 출처(`volume:<이름>` · `surface:<종류>`)를 실어 Ability 디버거 · 동작 추적(`action.trace`)에 남는다. 진입 · 이탈 · 전환은 고정 용량 기록(`collectEventLog`)에도 든다.
 *          게임 스레드에서 틱 뒤에 부른다(물리 자리 읽기 · 동작이 오브젝트를 만들고 지운다).
 *          나타남(`setIgnoreSpawnInside`): 기본은 트리거 계약대로 안에서 생긴 대상도 진입이다. 켜면 활성자 볼륨과 같은 판정(`TriggerSpawnInterval`)으로 나타난 대상을
 *          나갈 때까지 대상으로 세지 않는다(진입 · 체류 없음) — 나갔다 다시 들어오면 진입이다.
 *          판정 자리: 대상 기록(진입 · 이탈 기록 포함)은 모든 넷 월드가 같이 하고, 처리기 사건은 모듈 종류의 판정 자리(`IZoneBehavior::getAuthority`)가 이 월드를 고를 때만 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/IZoneBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneCompiledBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneOccupantIndex.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /** @brief 지역 기록 한 줄의 사건입니다. */
    ENUM()
    enum class ZoneLogEvent : uint8
    {
        Enter = 0,
        Exit,
    };

    /** @brief 지역 기록 한 줄입니다(진단 HUD 섹션 `zone`). */
    struct ZoneLogEntry
    {
        hashed_string    _source{};
        GameObjectHandle _target{};
        float32          _timeInside{ 0.0f };
        ZoneLogEvent     _event{ ZoneLogEvent::Enter };
    };

    /**
     * @class ZoneTracker
     * @brief 입력 하나(볼륨 · 표면 종류)의 대상 기록과 사건 분배입니다(파일 머리말 참고).
     */
    class SW_GAME_API ZoneTracker
    {
    public:
        /** @brief 근처 역할의 기본 반경(m)입니다. 할 일 모듈은 값 `radius` 로 바꾼다. */
        static constexpr float32 kDefaultNearbyRadius = 3.0f;
        /** @brief 기록 고리의 칸 수입니다. */
        static constexpr uint32 kLogCapacity = 32;

        /** @brief 모듈 하나가 붙든 대상 하나입니다(들어온 개체의 역할을 푼 것 — 탑승자 · 탈것 · 근처). */
        struct ModuleTarget
        {
            GameObjectHandle   _target{};
            ZoneBehaviorMemory _memory{};
            uint32             _module{ 0 }; ///< 프로필 순서의 모듈 번호
        };

        /** @brief 대상 하나의 기록입니다. */
        struct OccupantRecord
        {
            GameObjectHandle     _target{};
            ZoneSample           _sample{};
            vector<ModuleTarget> _listModuleTarget{}; ///< 진입을 부르고 아직 이탈을 부르지 않은 모듈 · 대상(기억도 대상마다다)
            uint32               _touchGeneration{ 0 };
            uint8                _bEntered{ SW_FALSE };
            uint8                _arrReserved[3]{};
        };

        ZoneTracker();

        /** @brief 이미 안에 있는 채로 나타난 대상을 세지 않을지(참) 정합니다(기본 거짓). 입력(볼륨)이 정한다. */
        void setIgnoreSpawnInside( bool bIgnore ) { _bIgnoreSpawnInside = bIgnore ? SW_TRUE : SW_FALSE; }
        /** @brief 입력이 나타났습니다(볼륨 시작 · 다시 켜짐) — 나타남 창을 다시 열고, 나타남으로 빠져 있던 대상을 잊는다. */
        void markAppeared( const GameObjectManager& manager );

        /** @brief 이번 프레임의 알림을 시작합니다. 이 뒤 `touch` 하지 않은 대상은 `dispatchOverlapEvents` 에서 나간다. */
        void beginFrame();
        /** @brief 대상 @p target 이 이번 프레임에 안에 있다고 알립니다. 위치 값 @p sample 의 시간은 이 클래스가 센다. 나타남으로 빠진 대상(`setIgnoreSpawnInside`)은 대상이 되지 않는다. */
        void touch( const GameObject& target, const ZoneSample& sample );
        /**
         * @brief 이번 프레임을 마칩니다 — 새 대상은 진입, 남은 대상은 체류(게임 초 @p deltaTime), 알리지 않은 대상은 이탈을 처리기에 넘깁니다.
         * @param source 동작 · 이펙트에 실을 출처입니다.
         */
        void dispatchOverlapEvents( GameObjectManager& manager, const ZoneCompiledProfile& profile, const ActionSource& source, float32 deltaTime );
        /** @brief 남은 대상을 모두 내보냅니다(입력이 끝날 때 — 영역 제거 · 씬 전환). */
        void exitAllOccupants( GameObjectManager& manager, const ZoneCompiledProfile& profile, const ActionSource& source );
        /** @brief 입력이 시작할 때 모듈마다 한 번(대상과 상관없는 일 — 내비 비용)입니다. */
        static void onZoneOpened( GameObjectManager& manager, const ZoneCompiledProfile& profile );

        /** @brief 대상 @p target 의 기록입니다. 안에 없으면 nullptr 입니다. */
        const OccupantRecord*         findOccupancy( GameObjectHandle target ) const;
        const vector<OccupantRecord>& getOccupants() const { return _listOccupancy; }
        /** @brief 최근 진입 · 이탈 기록(오래된 것부터)을 @p outListEntry 에 붙입니다. */
        void collectEventLog( vector<ZoneLogEntry>& outListEntry ) const;

    private:
        /** @brief 사건 종류입니다. */
        ENUM()
        enum class Event : uint8
        {
            Enter = 0,
            Stay,
            Exit,
        };

        /**
         * @brief 기록 하나의 모듈마다 대상 역할을 다시 풀어, 새로 대상이 된 것에는 진입 · 이제 대상이 아닌 것에는 이탈 · 남은 것에는 체류를 넘깁니다. @p bInside 가 false(나갔다)면 붙든 대상 모두에 이탈입니다.
         * @details 역할의 답은 안에 있는 동안 바뀐다(타고 내림 · 근처를 드나듦). 나가는 때 다시 푼 답에만 이탈을 주면, 안에서 내린 탑승자에게 건 것이 남는다.
         */
        void updateModuleTargets( GameObjectManager& manager, const ZoneCompiledProfile& profile, const ActionSource& source, OccupantRecord& occupancy, bool bInside, float32 deltaTime );
        /** @brief 대상 하나에 모듈의 사건 @p event 를 넘깁니다. */
        static void dispatch( GameObjectManager& manager, const ZoneCompiledBehavior& module, const ActionSource& source, const OccupantRecord& occupancy, GameObject& target, ZoneBehaviorMemory& memory, Event event, float32 deltaTime );
        /** @brief 모듈 @p module 의 대상 역할을 @p occupant 기준으로 풉니다. 근처 역할은 후보를 이 추적기의 작업 목록에 받는다. */
        void resolveRoleTargets( GameObjectManager& manager, const ZoneCompiledBehavior& module, GameObject& occupant, vector<GameObject*>& outListTarget );
        void appendLog( const ActionSource& source, const OccupantRecord& occupancy, ZoneLogEvent event );
        /** @brief 안에 든 @p target 을 나타남으로 뺄지입니다(`setIgnoreSpawnInside`) — 이미 빠져 있었거나, 아직 대상이 아닌데 진입이 나타남에서 왔으면 뺀다(`_listSpawnHeldNext` 에 적는다). */
        bool holdSpawnedInside( const GameObject& target );

    private:
        vector<OccupantRecord>   _listOccupancy;
        vector<GameObjectHandle> _listSpawnHeld;     ///< 나타남으로 안에 있어 대상이 아닌 오브젝트(지난 프레임)
        vector<GameObjectHandle> _listSpawnHeldNext; ///< 이번 프레임에 다시 빠진 오브젝트 — 알리지 않은(밖에 나간) 것은 빠짐이 풀린다
        TriggerSpawnInterval     _spawnInterval;     ///< 나타남 판정(활성자 볼륨과 같은 판정)
        // 대상 풀기의 작업 목록 — 대상마다 매 프레임 부르므로 용량을 남겨 두고 다시 쓴다. 처리기는 추적기를 모르므로 사건 안에서 다시 들어오지 않는다.
        vector<GameObject*>                    _listTargetScratch;
        vector<Component*>                     _listKeyScratch;
        vector<ZoneOccupantCandidate>          _listCandidateScratch;
        RingBuffer<ZoneLogEntry, kLogCapacity> _listLog;
        uint32                                 _generation;
        uint8                                  _bIgnoreSpawnInside : 1;
    };
} // namespace sw
