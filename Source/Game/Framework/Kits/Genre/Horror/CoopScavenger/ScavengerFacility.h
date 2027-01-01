/**
 * @file ScavengerFacility.h
 * @brief 시설을 구현합니다. 시드로 방 그래프(정문, 방, 문, 잠긴 문, 고리 통로, 화재 출구)를 만들어 기반 `AreaGraph` 에 담고, 고철(가치, 무게, 양손)을 방마다 놓습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ScavengerMoonDef;

    class Archive;
    class ScavengerCatalog;
    class ValidationContext;

    /** @brief 주울 수 있는 것 하나(고철 또는 동료 시신)입니다. */
    REFLECT()
    struct ScavengerScrap
    {
        REFLECT_BODY();

        // 범위는 칸의 `PROPERTY( Min · Max )` 다 — 무게가 NaN 이면 이동 속도가, 음수 가치면 매입액이 깨진다. 시신 번호가 사람 수 안인지는 사람을 아는 `ScavengerExpedition` 이 본다.
        PROPERTY()
        hashed_string _scrapID{};
        PROPERTY()
        hashed_string _areaID{}; ///< 놓인 방이다(들려 있으면 비어 있다)
        PROPERTY( Min = 0 )
        float32 _weight{ 0.0f };
        PROPERTY()
        uint32 _uid{ 0 }; ///< 시설이 나눠 준 번호이다(0 은 아직 놓지 않은 것)
        PROPERTY( Min = 0 )
        int32 _value{ 0 };
        PROPERTY( Min = -1 )
        int32 _bodyOf{ constant::InvalidIndex::kInt32 }; ///< 시신이면 그 사람의 번호이다
        PROPERTY()
        int32 _day{ constant::InvalidIndex::kInt32 }; ///< 우주선에 실은 날이다(전멸 손실과 기록에 쓴다)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bTwoHanded{ SW_FALSE };

        bool isBody() const { return _bodyOf >= 0; }
    };

    /**
     * @class ScavengerFacility
     * @brief 위성 하나의 하루치 지도입니다. 방 id 는 `outside`(바깥), `ship`(우주선), `entrance`(정문 안), `room1`.. 이고 연결 종류는
     *        `Ship`, `MainEntrance`, `Door`, `FireExit` 입니다. 잠긴 문은 그 방의 잠금 해제 플래그(카탈로그 `<Facility unlockFlags>`, 플래그 표에 선언) 조건이라 `unlockDoor` 로 엽니다
     *        (열쇠와 자물쇠 따개를 쓰며, 플래그는 생성 때 빌립니다).
     * @details 방 n 은 앞선 방 하나에 이어 붙어 나무가 되고(잠금을 빼면 모든 방이 정문에서 닿는다), 확률로 고리 통로를 더하며, 정문에서 가장 먼 방부터
     *          화재 출구가 바깥으로 난다. 고철은 위성의 목록에서 `spawnWeight` 로 고르고, 가치는 정의 범위 x 위성 배율 x 날씨 배율이다.
     *          같은 시드와 같은 위성이면 같은 지도와 같은 고철이 나온다.
     */
    REFLECT( Abstract, ReadValidate = validateRead )
    class SW_KIT_API ScavengerFacility
    {
    public:
        REFLECT_BODY();

        /** @brief 지도를 만들 카탈로그와 문 잠금을 둘 플래그를 함께 빌립니다. 둘 다 시설보다 오래 살아야 합니다. */
        ScavengerFacility( const ScavengerCatalog& catalog, GameFlags& flags );

        /** @brief 지도를 만들고 고철을 놓습니다. 회사 위성이면 바깥과 우주선만 있습니다. 지도를 읽다 실패하면 false 를 반환합니다. */
        [[nodiscard]] bool createLayout( const ScavengerMoonDef& moon, uint32 seed, float32 valueScale );
        /**
         * @brief 하루를 끝냅니다. 바닥 고철을 비우고 빌린 플래그에서 문 잠금 해제(카탈로그 `<Facility unlockFlags>`)를 지웁니다 — 다음 날의 시설로 넘어가지 않는다.
         * @details 플래그를 빌려준 쪽의 다른 판 수명 플래그는 건드리지 않는다. 판의 끝(`WorldSubsystem::endRun`)은 하루의 끝과 다르고, 시설은 미니게임 안에서 여러 번 비워진다.
         */
        void clear();

        // 자리 id 는 틱마다 비교한다. 글 상수로 두면 부를 때마다 이름을 만들어(intern 표 찾기) 한 번 만든 이름을 돌려준다. 그래프를 짓는 쪽이 id 의 주인이다.
        /** @brief 우주선 자리 id(`ship`)입니다. */
        static const hashed_string& getShipAreaID();
        /** @brief 바깥 자리 id(`outside`)입니다. */
        static const hashed_string& getOutsideAreaID();

        /** @brief 잠긴 문(그 방으로 들어가는 문)을 엽니다. 잠겨 있었으면 true 를 반환합니다. */
        bool unlockDoor( const hashed_string& roomID );
        /** @brief 보안 문(잠긴 채 생성된 문)을 원격으로 여닫습니다. 그 방에 보안 문이 없으면 false 를 반환합니다. */
        bool toggleDoor( const hashed_string& roomID );
        bool isSecurityDoor( const hashed_string& roomID ) const;
        /** @brief 만든 순서의 첫 보안 문이 있는 방입니다. 없으면 빈 이름입니다. */
        hashed_string getFirstSecurityDoor() const;
        /** @brief 지금 열려 있는 보안 문의 수입니다(잠긴 채 생성된 문 가운데 잠금 해제 플래그가 선 것). */
        int32 getOpenDoorCount() const;
        bool  canTraverse( const hashed_string& fromID, const hashed_string& toID ) const;
        /** @brief 열린 길로 몇 걸음인지입니다(같은 곳이면 0). 길이 없으면 값이 없다. */
        [[nodiscard]] optional<int32> computeStepDistance( const hashed_string& fromID, const hashed_string& toID ) const;
        /** @brief @p fromID 에서 열린 길로 닿는 모든 방까지의 길입니다. 목표가 여럿이면 `computeStepDistance` 를 되풀이하지 않고 이것을 한 번 만듭니다. */
        AreaRoutes computeRoutes( const hashed_string& fromID ) const { return _graph.computeRoutes( fromID, *_pFlags ); }
        /** @brief 지도에서 @p fromID 가 @p toID 를 보는 단위 방향(x, y = 월드 x, z)입니다. 같은 자리거나 없는 곳이면 0 입니다. */
        float2 computeDirection( const hashed_string& fromID, const hashed_string& toID ) const;
        /** @brief @p areaID 에서 @p facing 다음의(@p step 이 양수면 시계 방향) 이웃을 보는 방향입니다. 이웃이 없으면 @p facing 입니다. */
        float2 computeTurnedFacing( const hashed_string& areaID, const float2& facing, int32 step ) const;
        /** @brief 바닥에 놓고 새 고유 번호를 반환합니다. */
        uint32 placeScrap( const ScavengerScrap& scrap, const hashed_string& areaID );
        /** @brief 바닥에서 집어 올립니다. 그 방에 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryTakeScrap( uint32 uid, const hashed_string& areaID, ScavengerScrap& outScrap );

        const AreaGraph&              getGraph() const { return _graph; }
        const vector<ScavengerScrap>& getGroundScrap() const { return _listGroundScrap; }
        const ScavengerScrap*         findGroundScrap( uint32 uid ) const;
        /** @brief 바닥 고철 가치의 합을 반환합니다(시신은 제외합니다). */
        int32 computeGroundValue() const;

        /**
         * @brief 지도를 만든 위성 id 와 시드, 바닥 고철, 다음 고유 번호, 방 수, 잠긴 문 수를 씁니다(모두 리플렉션 상태 칸 — 범위는 칸의 `PROPERTY( Min )`).
         *        그래프는 위성과 시드로 다시 만들 수 있으므로 저장하지 않고, 문 잠금 해제가 든 빌린 플래그도 저장하지 않습니다(주인이 저장합니다).
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 그래프는 빌린 카탈로그의 위성으로 다시 만듭니다(`rebuildLayoutAfterRead`). 데이터가 깨졌거나
         *        카탈로그에 없는 위성이면 false 를 반환하고 상태는 그대로입니다(`validateRead`). 원정의 상태 칸으로 실릴 때도 같은 검사와 다시 만들기가 돈다.
         */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }
        /** @brief 칸 사이 검사입니다. 만든 지도면 시드가 0 이 아니고 그 위성으로 그래프가 다시 만들어졌어야 하며, 바닥 고철 번호는 1 이상 다음 번호 미만입니다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)입니다. 읽은 위성 · 시드로 그래프와 잠긴 문을 다시 만듭니다(고철 배치는 버리고 읽은 바닥을 쓴다). 실패는 `validateRead` 가 거절한다. */
        static void rebuildLayoutAfterRead( void* pFacility );

    private:
        /** @brief 빌린 플래그를 반환합니다. */
        const GameFlags& getFlags() const { return *_pFlags; }

    private:
        /** @brief 만든 지도의 잠긴 문 하나입니다. 그래프와 같이 위성 · 시드로 다시 만들므로 저장하지 않는다. */
        struct LockedDoor
        {
            hashed_string _roomID{};
            FlagName      _unlockFlag{};
        };

        PROPERTY( NoSave )
        AreaGraph _graph; ///< 싣지 않고 읽은 뒤 위성 · 시드로 다시 만든다(`rebuildLayoutAfterRead`)
        PROPERTY( NoSave )
        vector<LockedDoor> _listLockedDoor{};
        PROPERTY( RuntimeState )
        vector<ScavengerScrap> _listGroundScrap{};
        PROPERTY( RuntimeState )
        hashed_string           _layoutMoonID{}; ///< 그래프를 만든 위성이다(비어 있으면 만든 적이 없다. `clear` 뒤에도 그래프와 함께 남는다)
        GameFlags*              _pFlags;         ///< 빌린 플래그(생성 때 정해져 늘 있다)
        const ScavengerCatalog* _pCatalog;       ///< 빌린 카탈로그이다(지도를 만들고 다시 만들 때 쓴다)
        PROPERTY( RuntimeState )
        uint32 _layoutSeed{ 0u }; ///< 그래프를 만든 시드
        PROPERTY( RuntimeState, Min = 1 )
        uint32 _nextUid{ 1u };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _roomCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lockedDoorCount{ 0 };
    };
} // namespace sw
