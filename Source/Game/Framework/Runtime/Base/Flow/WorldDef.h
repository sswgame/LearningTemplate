/**
 * @file WorldDef.h
 * @brief 갈 수 있는 곳 하나(팩의 `*.worlds.xml` 한 줄, `WorldCatalog`)입니다 — 여는 씬과 방식 · 상태 수명 · 함께 쓰는 단위 · 되돌리는 때 · 입구 · 데려가는 것.
 * @details 언리얼은 맵 이름 · 여행 URL · `PlayerStart` 태그 · 레벨 스트리밍 볼륨에 흩어지고, 유니티는 씬 목록과 게임 코드에 흩어지는 사실을 한 줄에 모은다.
 *          미니게임(`MinigameDef`)은 여기 또 적지 않는다 — 제 줄이 같은 바탕(`SceneEntryDef`)으로 씬과 방식을 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Game/Framework/Runtime/Base/Flow/SceneEntryDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    struct SceneDocument;

    /** @brief 떠난 곳의 상태가 얼마나 남는지입니다. */
    ENUM()
    enum class WorldLifetime : uint8
    {
        Save,    ///< 떠 두고 세이브에 싣는다
        Session, ///< 떠 두되 세이브에 싣지 않는다 — 게임을 다시 켜면 처음부터다
        Run,     ///< 판이 끝날 때까지 떠 둔다(`WorldSubsystem::endRun` 이 플래그의 `FlagLifetime::Run` 과 함께 끝낸다). 판 도중의 세이브에는 싣는다
        Discard, ///< 떠나면 버린다
    };

    /** @brief 이 곳의 사본 하나를 누가 함께 쓰는지입니다. 넷 세션에서 사본을 나누는 흐름은 아직 없어 데이터로만 든다(`WorldSubsystem` 은 세션이 열린 동안 씬을 바꾸는 이동을 거절한다). */
    ENUM()
    enum class WorldSharing : uint8
    {
        Solo,   ///< 혼자
        Party,  ///< 파티마다 한 벌(던전). 매칭 서버가 없는 게임은 세션 전체가 한 파티다
        Server, ///< 서버에 하나(마을)
    };

    /** @brief 떠 둔 상태를 처음으로 되돌리는 때입니다. */
    ENUM()
    enum class WorldReset : uint8
    {
        Never,      ///< 되돌리지 않는다
        GameDay,    ///< 떠난 뒤 게임 날짜가 바뀌었으면
        EveryEntry, ///< 다시 들어갈 때마다
    };

    /** @brief 입구 하나입니다. */
    REFLECT()
    struct SW_GAME_API WorldEntranceDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "name" )
        hashed_string _id{}; ///< 입구 이름(월드 안에서 하나뿐) — `world.travel( world, entrance )` 와 대체 입구가 가리킨다
        PROPERTY( Required )
        hashed_string _object{}; ///< 도착해 설 씬 오브젝트의 이름(그 자리와 바라보는 쪽에 선다)
    };

    /**
     * @brief 갈 수 있는 곳 하나입니다. `WorldCatalog` 가 읽고(글만 보는 검사는 읽기 오류), 씬을 읽어야 아는 검사는 `validateScene` 이 쿠킹 때 봅니다.
     * @details 하위 레벨(`SubLevel`)의 `_map` 은 얹을 씬이고, 바탕은 들어갈 때의 활성 씬이다. 상태는 바탕 씬이 들므로 바탕 씬의 월드가 상태를 버리면 함께 사라진다.
     *          데이터 레이어(`DataLayer`) 월드로 갈 때는 이 줄의 `when` · `carry*` 만 본다. 바탕 씬 월드의 것은 그 월드로 갈 때의 조건이다 — 레이어만 잠근 밤 지역처럼 둘은 다를 수 있다.
     */
    REFLECT()
    struct SW_GAME_API WorldDef : public SceneEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< 게임이 싣는 팩 전체에서 하나뿐인 id
        PROPERTY()
        WorldLifetime _lifetime{ WorldLifetime::Save }; ///< 상태 수명. 적기를 잊었을 때 진행을 잃는 쪽이 더 나빠 기본이 `Save` 다
        PROPERTY()
        WorldSharing _sharing{ WorldSharing::Solo }; ///< 함께 쓰는 단위
        PROPERTY()
        WorldReset _reset{ WorldReset::Never }; ///< 되돌리는 때
        PROPERTY( XMLForm = Repeated, Name = "Entrance" )
        vector<WorldEntranceDef> _listEntrance{}; ///< 입구들
        PROPERTY( Name = "fallback" )
        hashed_string _fallbackEntrance{}; ///< 재접속했을 때 있던 자리를 쓸 수 없으면 설 입구(이 월드의 입구 이름). 재접속 흐름이 생기면 읽는다
        PROPERTY( Name = "carryProgress" )
        bool _bCarryProgress{ true }; ///< 드나들 때 진행 플래그와 시계를 데려간다(떠나는 월드와 도착할 월드가 모두 참일 때). 거짓이면 이 씬의 것으로 시작하고, 나갈 때 바깥의 것을 덮지 않는다. 씬을 바꾸지 않는 `SubLevel` 은 적지 않는다
        PROPERTY( Name = "carryPlayer" )
        bool _bCarryPlayer{ true }; ///< 드나들 때 플레이어의 조종자(지갑 · 가방 · 퀘스트)와 폰의 상태를 데려간다(위 칸과 같은 규칙). 거짓이면 이 씬의 플레이어로 시작한다
        PROPERTY( Name = "neighbors" )
        vector<CatalogKey<WorldDef>> _listNeighbor{}; ///< 여기 있는 동안 맵 파일을 미리 읽을 월드들
        PROPERTY()
        string _layer{}; ///< 켤 데이터 레이어(`DataLayer` 만)
        PROPERTY()
        float3 _position{}; ///< 하위 레벨을 얹을 자리(바탕 씬의 절대 위치, `SubLevel` 만)
        PROPERTY( Units = rad )
        float3 _rotation{}; ///< 하위 레벨을 얹을 회전(라디안, `SubLevel` 만)
        PROPERTY( Min = 0.0, Units = s )
        Duration _disconnectedLinger{ Duration::zero() }; ///< 접속이 끊긴 플레이어의 몸이 남는 시간. 0 이면 바로 거둔다. 접속 종료 흐름이 생기면 읽는다 — 전투가 있는 곳은 10 초(끊어 도망치지 못하게), 마을은 0 초를 권한다
        PROPERTY( Name = "when" )
        string        _when{};      ///< 들어갈 조건 식(`ConditionExpr` — 떠나는 씬의 진행 플래그로 본다). 비면 늘 들어간다
        ConditionExpr _condition{}; ///< 읽을 때 `_when` 을 컴파일한 식

        /** @brief 씬을 바꿔 여는 월드면 true 입니다(`SceneSwitch` · `Streaming`). 그 씬의 주인이라 다른 월드가 같은 맵을 열지 못한다. */
        [[nodiscard]] bool isPrimaryScene() const { return _entry == SceneEntryMode::SceneSwitch || _entry == SceneEntryMode::Streaming; }
        /** @brief 떠날 때 상태를 떠 두면 true 입니다. */
        [[nodiscard]] bool shouldKeepState() const { return _lifetime != WorldLifetime::Discard && _reset != WorldReset::EveryEntry; }
        /** @brief 떠 둔 상태를 세이브에 실으면 true 입니다. */
        [[nodiscard]] bool shouldSaveState() const { return shouldKeepState() && _lifetime != WorldLifetime::Session; }
        /** @brief 이름 @p name 의 입구입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const WorldEntranceDef* findEntrance( const hashed_string& name ) const;
        /** @brief 하위 레벨로 얹을 때의 이름입니다(`world:<id>`). 미니게임 하위 레벨은 미니게임 이름을 그대로 쓴다 — 머리말이 있어 id 와 미니게임 이름이 같아도 한 씬에서 부딪히지 않는다. */
        [[nodiscard]] string makeSubLevelName() const;
        /** @brief 맵 씬의 오브젝트 @p object 가 활성 씬에서 갖는 이름입니다 — 하위 레벨의 멤버는 `<하위 레벨 이름>/<이름>` 이다(`makeSubLevelName`). */
        [[nodiscard]] hashed_string makeObjectName( const hashed_string& object ) const;

        /** @brief 글만 보고 아는 조합(레이어 칸 · 자리 칸 · 겹친 입구 · 레이어 월드의 수명 · 제 시계를 가진 월드의 날짜 되돌리기 · 하위 레벨의 데려가기 칸)을 봅니다. 틀린 것마다 @p context 에 오류를 적고 하나라도 있으면 false 입니다. */
        [[nodiscard]] bool validateProperties( ValidationContext& context ) const;
        /**
         * @brief 맵 씬 @p document 를 읽어야 아는 조합을 봅니다 — 데이터 레이어를 쓰는 씬을 하위 레벨로 열기, 셀을 나눈 하위 레벨의 회전, 스트리밍하지 않는 씬을 `Streaming` 으로 열기, 없는 레이어 · 입구 오브젝트, 셀에 든 입구 오브젝트.
         * @param document 스트리밍하는 씬이면 셀로 나눈 문서입니다(`SceneCellSplitter::split`) — 나누기 전에는 어느 오브젝트가 늘 올라 있는지 모른다.
         * @return 틀린 것마다 오류를 남기고 하나라도 있으면 false 입니다.
         */
        [[nodiscard]] bool validateScene( const SceneDocument& document ) const;
        /** @brief 맵 씬 @p document 에 @p role 이 가리키는 오브젝트 @p object 가 있고 스트리밍 셀에 들지 않았는지 봅니다(입구 · 전환의 시퀀스). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateSceneObject( const SceneDocument& document, const hashed_string& object, string_view role ) const;
    };
} // namespace sw
