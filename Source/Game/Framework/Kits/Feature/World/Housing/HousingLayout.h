/**
 * @file HousingLayout.h
 * @brief 부지 하나의 배치(부품 · 변환) · 배치 검증 · 비용과 회수 · 되돌리기를 정의합니다. 씬과 무관한 규칙이라 단위 테스트가 그대로 돈다.
 * @details 저장 정본은 부지 id · 안정 배치 id · 부품 id/판 · 변환이다 — 씬의 임시 `GameObjectHandle` 은 싣지 않고, 뷰(`HousingPlotComponent`)가 이 배치에서 다시 세운다.
 *          언리얼 Fortnite 건축 · 발하임 · 심즈 모두 배치 목록(조각 종류 + 변환)을 저장하고 액터는 불러올 때 다시 만든다(기억에 의존한 비교). 되돌리기는 부지 편집 세션의 것이라
 *          싣지 않는다 — 심즈도 건축 모드를 나가면 되돌리기가 사라진다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingPartCatalog.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class Wallet;

    /** @brief 배치 모드입니다. 격자는 칸 · 90 도로 맞추고, 자유는 자리와 각을 그대로 둡니다(부지와 부품이 모두 허락할 때만). 소켓 스냅은 두 모드 모두 먼저 봅니다. */
    ENUM()
    enum class HousingPlacementMode : uint8
    {
        Grid = 0,
        Free,
    };

    /** @brief 배치 · 치우기 · 옮기기 · 되돌리기의 결과입니다. `Ok` 가 아니면 아무것도 바뀌지 않았고 값이 그 까닭입니다(고스트가 보여 준다). */
    ENUM()
    enum class HousingPlaceResult : uint8
    {
        Ok = 0,
        UnknownPart,
        UnknownPlacement,
        OutOfPlot,
        BadLevel,
        Overlap,
        NoSupport,      ///< 바닥 없는 벽 · 가구, 받칠 벽 없는 위층 바닥
        SupportsOthers, ///< 위에 놓인 것을 받치고 있어 치우거나 옮길 수 없다
        FreePlacementNotAllowed,
        NotEnoughFunds,
        NothingToUndo,
        NothingToRedo,
        UnknownPlot,        ///< 네트워크: 서버에 그 id 의 부지가 없다
        NotOwner,           ///< 네트워크: 요청한 연결이 부지의 주인이 아니다(남의 부지 · 주인 없는 부지) — 차지 요청이면 이미 주인이 있다
        OutOfReach,         ///< 네트워크: 서버가 아는 요청자 자리에서 부지의 `_maxReach` 보다 멀다
        RateLimited,        ///< 네트워크: 연결의 틱당 요청 상한을 넘었다 — 판정하지 않았다
        Pending,            ///< 네트워크 클라이언트: 요청을 보냈고 서버의 답을 기다린다(아무것도 바뀌지 않았다)
        NotEnoughMaterials, ///< 부품의 재료가 가방에 없다
        NoRoomForRefund,    ///< 돌려받을 재료가 가방에 들어가지 않는다
        InUse,              ///< 쓰고 있는 가구(내용 있는 보관함 · 앉은 좌석)는 치우지 못한다
        MaxExpansion,       ///< 더 넓힐 단계가 없다
        LandTaken,          ///< 넓힐 칸이 공유 땅 밖이거나 다른 키트의 것이다
        NotOpen,            ///< 방문을 받지 않는 부지다
        VisitorsFull,       ///< 이번에 연 동안 받을 수 있는 방문자가 다 찼다
    };

    /** @brief 부지 안의 변환입니다. 자리는 부지 원점 기준 XZ(m, 점유 칸의 가운데), 층은 0 부터, 요는 라디안(0 ~ 2π)입니다. */
    REFLECT()
    struct HousingTransform
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 0 )
        int32 _level{ 0 };
        PROPERTY( Min = 0 )
        float32 _yaw{ 0.0f }; ///< 위 끝(2π)은 열린 경계라 레이아웃 본문이 본다

        bool operator==( const HousingTransform& other ) const
        {
            return _position._x == other._position._x && _position._y == other._position._y && _level == other._level && _yaw == other._yaw;
        }
    };

    /** @brief 놓인 부품 하나입니다. `_placementID` 는 부지 안에서 다시 쓰지 않는 안정 id 입니다(0 은 없음). */
    REFLECT()
    struct HousingPlacement
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        uint32 _placementID{ 0 };
        PROPERTY()
        hashed_string _partID{};
        PROPERTY()
        int32 _partVersion{ 0 };
        PROPERTY()
        HousingTransform _transform{};
        PROPERTY()
        bool _bSwitchedOn{ false }; ///< 켠 조명
    };

    /** @brief 놓으려는 것입니다. 변환은 조준 · 지면 투영의 날 값이고 스냅은 레이아웃이 합니다. */
    struct HousingCandidate
    {
        hashed_string        _partID{};
        HousingTransform     _transform{};
        HousingPlacementMode _mode{ HousingPlacementMode::Grid };
    };

    /** @brief 검증 결과입니다. 스냅한 변환 · 덮는 칸 · 값과 까닭을 함께 돌려줘 고스트가 그대로 그립니다. */
    struct HousingPlacementValidation
    {
        HousingPlaceResult _result{ HousingPlaceResult::Ok };
        HousingTransform   _transform{};
        int2               _cellMin{};
        int2               _cellMax{};
        int32              _cost{ 0 };
        uint32             _socketPlacementID{ 0 }; ///< 소켓에 붙었으면 그 배치(0 은 격자 · 자유)
    };

    /** @brief 부지 확장 한 단계입니다 — 넓힌 뒤의 전체 칸 수와 값. 원점은 그대로이고 +X · +Z 로만 넓어져 놓인 것이 옮겨지지 않습니다. */
    REFLECT()
    struct HousingPlotExpansion
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Max = 64 )
        int32 _sizeX{ 8 };
        PROPERTY( Min = 1, Max = 64 )
        int32 _sizeZ{ 8 };
        PROPERTY( Min = 0 )
        int32 _price{ 0 };
    };

    /** @brief 부지 하나의 설정입니다(씬 데이터 — 부지 컴포넌트의 PROPERTY). 칸 크기 · 층 높이는 카탈로그가 정본입니다. */
    REFLECT()
    struct HousingPlotDesc
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _plotID{}; ///< 세이브가 부지를 가리키는 id. 다른 부지의 세이브는 읽지 않는다
        PROPERTY( Min = 1, Max = 64 )
        int32 _sizeX{ 8 };
        PROPERTY( Min = 1, Max = 64 )
        int32 _sizeZ{ 8 };
        PROPERTY( Min = 1, Max = 8 )
        int32 _levelCount{ 2 };
        PROPERTY( Min = 1, Max = 1024 )
        int32 _historyLimit{ 64 }; ///< 되돌릴 수 있는 편집 수
        PROPERTY()
        bool _bFreePlacement{ false }; ///< 자유 배치를 허락한다(부품도 허락해야 한다)
        PROPERTY( Min = 0.0, Units = m )
        float32 _maxReach{ 0.0f }; ///< 네트워크: 서버가 아는 요청자 자리에서 편집할 자리까지의 XZ 거리 상한. 0 은 거리 제한이 없는 건축 모드(심즈 · 하우징 화면)다
        PROPERTY( Min = 0 )
        int32 _price{ 0 }; ///< 부지 값. 0 보다 크면 사서 차지해야 짓는다
        PROPERTY()
        vector<HousingPlotExpansion> _listExpansion{}; ///< 차례대로 사는 확장 단계

        /** @brief 확장 @p level 단계(0 은 처음 크기)의 칸 수(x, z)입니다. */
        int2 computeSize( int32 level ) const
        {
            if ( level <= 0 )
                return int2{ _sizeX, _sizeZ };
            const HousingPlotExpansion& expansion = _listExpansion[static_cast<size_t>( level - 1 )];
            return int2{ expansion._sizeX, expansion._sizeZ };
        }
        /** @brief 가장 넓을 때의 칸 수입니다. */
        int2 computeMaxSize() const { return computeSize( static_cast<int32>( _listExpansion.size() ) ); }
        /** @brief 단계마다 앞보다 좁아지지 않고 넓이가 늘면 true 입니다(좁아지면 놓인 것이 부지 밖에 남는다). */
        bool isExpansionOrdered() const
        {
            for ( int32 level = 1; level <= static_cast<int32>( _listExpansion.size() ); ++level )
            {
                const int2 previous = computeSize( level - 1 );
                const int2 next     = computeSize( level );
                const bool bSmaller = next._x < previous._x || next._y < previous._y;
                const bool bSame    = next._x == previous._x && next._y == previous._y;
                if ( bSmaller || bSame )
                    return false;
            }
            return true;
        }
    };

    /**
     * @class HousingLayout
     * @brief 부지 하나의 배치 목록과 칸 점유입니다. 놓기 · 치우기 · 옮기기는 검증하고, 값을 지갑에서 받고 돌려주며, 되돌리기 이력에 남깁니다.
     * @details 규칙(첫 판 — 안정성 시뮬레이션은 없다):
     *          - 바닥: 0 층은 땅에, 위층은 덮는 칸 하나 이상이 아래층 구조물(벽) 위여야 한다.
     *          - 구조물 · 가구: 덮는 모든 칸에 같은 층 바닥이 있어야 하고, 구조물 · 가구끼리 칸을 나누지 않는다. 바닥끼리도 나누지 않는다.
     *          - 받치는 것(바닥 위의 벽 · 가구, 벽 위의 바닥)이 남으면 치우거나 옮길 수 없다(`SupportsOthers`).
     *          되돌리기는 편집의 역(놓기 ↔ 치우기, 옮기기 ↔ 옛 자리)이고 값도 그대로 되돌린다(놓기의 역은 낸 값 전부를 돌려준다). 지갑이 모자라면 거절하고 이력은 그대로다.
     *          스레드: 게임 스레드에서만 쓴다.
     */
    REFLECT()
    class SW_KIT_API HousingLayout
    {
    public:
        /** @brief 벽(구조물)으로 둘러싸인 방 하나입니다(림월드 방 · 심즈 방 평가). 문은 구조물이라 벽처럼 방을 가른다. */
        struct Room
        {
            vector<uint32> _listPlacementID{}; ///< 방 안 바닥 · 가구의 배치 id(둘러싼 벽은 이웃 방이 나눠 쓰므로 세지 않는다)
            int32          _level{ 0 };
            int32          _cellCount{ 0 };
            int32          _decor{ 0 };        ///< `_listPlacementID` 부품의 `decor` 합
            uint32         _functionMask{ 0 }; ///< 안에 든 가구의 `HousingFurnitureFunction` 비트

            bool hasFunction( HousingFurnitureFunction function ) const { return ( _functionMask & ( 1u << static_cast<uint32>( function ) ) ) != 0; }
        };

        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "HOUS" };
        static constexpr int32           kMaxVisitors = 64; ///< 한 번 연 동안 세는 방문자 수

        HousingLayout();

        /** @brief 부지를 엽니다. 배치 · 이력을 비우고 다음 id 를 1 로 둡니다. 카탈로그(공유 캐시의 한 벌)와 값을 내고 받는 지갑(카탈로그 통화)은 레이아웃보다 오래 살아야 합니다. */
        void initialize( const HousingPlotDesc& settings, const HousingPartCatalog& catalog, Wallet& wallet );
        /** @brief 빌린 카탈로그만 @p catalog 로 바꿉니다(배치 · 땅 · 지갑은 그대로). 배치가 새 판에 맞는지는 이어 읽는 `readState` 가 본다 — 디렉터의 읽기 길만 부른다. */
        void relinkCatalog( const HousingPartCatalog& catalog ) { _pCatalog = &catalog; }
        /**
         * @brief 재료를 쓰고 돌려받는 가방입니다(조종자의 가방). 편집 · 미리보기 전에 부르는 쪽이 지금 가방을 건넨다 — 가방은 다시 열리면 주소가 바뀔 수 있다.
         * @details nullptr 면 재료가 있는 부품은 놓지 못한다(`NotEnoughMaterials`).
         */
        void bindMaterialBag( Inventory* pBag ) { _pMaterialBag = pBag; }
        /**
         * @brief 공유 땅(`LandRegistry` — 판 상태)에서 부지 전체를 차지합니다. 부지 칸 (0, 0) 이 땅 칸 @p origin 이고 칸 크기가 같아야 합니다(부르는 쪽이 본다).
         * @details 주인 이름은 `Housing.<부지 id>` 다. 막힘이 아닌 차지(다른 키트가 그 칸에 놓지 못하지만 길은 지난다)이고, 남의 칸이 하나라도 있으면 아무것도 차지하지 않고 false 다 —
         *          두 키트(밭 · 도시 · 전장)가 한 맵에서 같은 칸을 쓰지 않는다. 땅이 없는 부지는 부르지 않는다(차지 없음).
         */
        [[nodiscard]] bool claimLand( LandRegistry& land, const int2& origin );
        /** @brief 차지한 땅을 반납합니다(부지를 닫을 때). 차지하지 않았으면 아무것도 하지 않는다. */
        void releaseLand();
        /** @brief 부지 값(`_price`)을 지갑에서 냅니다. 주인을 정하는 것은 부르는 쪽입니다. 돈이 모자라면 `NotEnoughFunds`. */
        [[nodiscard]] HousingPlaceResult buyPlot();
        /** @brief 다음 확장 단계를 사서 부지를 넓힙니다. 공유 땅을 차지한 부지면 새 칸도 차지합니다. */
        [[nodiscard]] HousingPlaceResult expand();
        /** @brief 방문을 받거나 그만 받습니다. 그만 받으면 다녀간 사람 목록을 비워 다음에 다시 셉니다. */
        void setOpenToVisitors( bool bOpen );
        /**
         * @brief 주인이 아닌 @p visitorID 의 방문을 셉니다. 연 동안 같은 방문자는 한 번만 셉니다. 주인인지는 부르는 쪽이 봅니다.
         * @details 방문자 id 는 저장 · 복제하지 않는다(다른 사람의 주체가 클라이언트에 가지 않게 한다).
         */
        [[nodiscard]] HousingPlaceResult visit( uint64 visitorID );
        bool                             isOpenToVisitors() const { return _bOpenToVisitors == SW_TRUE; }
        int32                            getVisitCount() const { return _visitCount; }
        /** @brief 배치 델타에 실리지 않는 것(크기 · 방문)이 바뀔 때마다 오릅니다. 복제가 상태를 통째로 보낼 때를 압니다. */
        uint32 getStateRevision() const { return _stateRevision; }
        /** @brief 지금 부지의 칸 수입니다(확장 단계까지). */
        int32 getSizeX() const { return _settings.computeSize( _expansionLevel )._x; }
        int32 getSizeZ() const { return _settings.computeSize( _expansionLevel )._y; }
        /** @brief 공유 땅을 차지했으면 true 입니다. */
        bool hasClaimedLand() const { return _land.isBound(); }

        /** @brief 스냅하고 검증합니다. 아무것도 바꾸지 않습니다(고스트 미리보기). */
        HousingPlacementValidation evaluate( const HousingCandidate& candidate ) const;
        /** @brief 놓습니다. `Ok` 면 @p outPlacementID 에 새 id 를 담습니다. */
        HousingPlaceResult place( const HousingCandidate& candidate, uint32& outPlacementID );
        /** @brief 치우고 부품의 회수 비율만큼(내림) 돌려받습니다. */
        HousingPlaceResult remove( uint32 placementID );
        /** @brief 같은 부품을 새 변환으로 옮깁니다(값 없음). */
        HousingPlaceResult move( uint32 placementID, const HousingTransform& rawTransform, HousingPlacementMode mode );
        HousingPlaceResult undo();
        HousingPlaceResult redo();
        /** @brief 배치의 켬 상태를 바꿉니다(이력에 남기지 않는다). 없는 배치면 아무것도 하지 않습니다. */
        void setSwitched( uint32 placementID, bool bSwitchedOn );
        /** @brief 치울 수 없는 배치(`InUse`)를 통째로 바꿉니다. 가구 상태(`HousingFurnitureState`)가 알린다. */
        void setLockedPlacements( vector<uint32> listPlacementID ) { _listLockedID = std::move( listPlacementID ); }
        /** @brief 되돌리기 이력을 비웁니다. 부지의 주인이 바뀌면 앞 주인의 편집을 되돌리지 못하게 한다. */
        void clearHistory();
        /**
         * @brief 다음 되돌리기(@p bRedo 면 다시 하기)가 건드릴 자리를 @p outListTarget 에 더합니다(놓기 · 치우기는 하나, 옮기기는 떠나는 자리와 닿는 자리 둘).
         *        서버가 그 편집을 거리로 판정할 때 쓴다. 할 것이 없으면 아무것도 더하지 않는다.
         */
        void collectHistoryTargets( bool bRedo, vector<HousingTransform>& outListTarget ) const;
        /**
         * @brief 배치 목록을 통째로 바꿉니다(네트워크 클라이언트가 받은 델타를 적용한 목록). 세이브 읽기와 같은 검사(id 순서 · 다음 id · 카탈로그 · 판 · 규칙)를 거치고,
         *        어기면 까닭을 남기고 지금 배치를 그대로 둔 채 false 입니다. 되면 이력을 비우고 판이 오른다.
         */
        [[nodiscard]] bool applyPlacements( uint32 nextPlacementID, vector<HousingPlacement> listPlacement );
        /** @brief id 오름차순 목록 @p listPlacement 에서 @p placementID 가 들 자리입니다(같은 id 가 있으면 그 자리, 없으면 끼울 자리). */
        [[nodiscard]] static size_t computePlacementInsertIndex( const vector<HousingPlacement>& listPlacement, uint32 placementID );

        const HousingPlacement*         findPlacement( uint32 placementID ) const;
        const vector<HousingPlacement>& getPlacements() const { return _listPlacement; }
        /** @brief 놓인 부품의 `_decor` 합입니다. 배치에서 셈하므로 따로 저장 · 복제하지 않습니다. */
        int32 computeDecorScore() const;
        /** @brief 벽으로 닫힌 방을 @p outListRoom 에 담습니다(층 · 칸 순). 바닥 칸끼리 이어지며, 부지 밖이나 바닥 없는 칸에 닿는 덩어리는 방이 아닙니다. */
        void computeRooms( vector<Room>& outListRoom ) const;
        /**
         * @brief 지금 사는 입주 NPC 를 @p outListResident 에 담습니다. 카탈로그 순서로 한 명이 침실 하나를 차지하고, 펫 조건은 @p listPetID 로 봅니다.
         * @details 방과 파티에서 셈하므로 따로 저장 · 복제하지 않는다 — 방이 헐리면 나가고 다시 지으면 돌아온다(호감은 평판에 남는다).
         */
        void                      computeResidents( const vector<hashed_string>& listPetID, vector<const HousingResidentDef*>& outListResident ) const;
        const HousingPlotDesc&    getSettings() const { return _settings; }
        const HousingPartCatalog* getCatalog() const { return _pCatalog; }
        uint32                    getNextPlacementID() const { return _placementIDAllocator.getNextValue(); }
        /** @brief 배치가 바뀔 때마다 오릅니다. 뷰가 다시 맞출 때를 압니다. */
        uint32 getRevision() const { return _revision; }
        /** @brief 부지 기준 3D 자리(층 높이를 더한 바닥)입니다. */
        float3 computeLocalPosition( const HousingTransform& transform ) const;
        /** @brief 부지 기준 광선(@p localOrigin, @p direction)이 층 @p level 의 바닥 평면과 만나는 XZ 입니다(화면 조준 → 지면 투영). 평면과 나란하거나 뒤쪽이면 false 입니다. */
        [[nodiscard]] bool projectRay( const float3& localOrigin, const float3& direction, int32 level, float2& outPosition ) const;

        /**
         * @brief 부지 id · 다음 id · 배치(id, 부품 id, 판, 변환)를 씁니다. 읽을 때 카탈로그로 부품을 찾고(지운 부품은 `replaces` 로 이어받은 부품), 판이 `minLoadVersion` ~ `version` 밖이면,
         *        다른 부지의 세이브이거나 배치가 지금 규칙(부지 밖 · 겹침 · 받침)을 어기면 거절하고 까닭을 남깁니다. 이력은 비웁니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        friend struct HousingLayoutTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이력 한 칸입니다. 놓기는 `_after`, 치우기는 `_before`, 옮기기는 둘 다를 듭니다(있는 쪽이 편집의 종류다). `_amount` 는 낸 값(놓기) · 돌려받은 값(치우기)입니다. */
        struct Edit
        {
            optional<HousingPlacement> _before{};
            optional<HousingPlacement> _after{};
            int64                      _amount{ 0 };
            ItemStackList              _materials{}; ///< 쓴 재료(놓기) · 돌려받은 재료(치우기)
        };

        /** @brief 소켓 · 격자 스냅을 합니다(검증 없음). 자유 배치를 허락하지 않으면 그 결과입니다. @p ignoreID 의 소켓에는 붙지 않습니다(옮기는 자신). */
        HousingPlacementValidation snap( const HousingPartDef& part, const HousingCandidate& candidate, uint32 ignoreID ) const;
        bool                       hasMaterials( const ItemStackList& materials ) const;
        /** @brief 변환이 덮는 칸(양 끝 포함)입니다. 회전한 점유 상자의 축 정렬 상자로 셉니다. */
        void computeCells( const HousingPartDef& part, const HousingTransform& transform, int2& outMin, int2& outMax ) const;
        /** @brief 층 · 부지 범위 · 겹침 · 받침을 봅니다. @p ignoreID 의 칸은 빈 칸으로 봅니다. */
        HousingPlaceResult validateFootprint( const HousingPartDef& part, const HousingTransform& transform, uint32 ignoreID, int2& outMin, int2& outMax ) const;
        bool               isSupported( const HousingPartDef& part, int32 level, const int2& cellMin, const int2& cellMax, uint32 ignoreID ) const;
        /** @brief @p placement 를 빼면 받침을 잃는 배치가 있으면 true 입니다. */
        bool supportsOthers( const HousingPlacement& placement ) const;
        /** @brief 칸 점유 표의 자리입니다(층 · 층수 · z · x 순). */
        size_t computeCellIndex( HousingPartLayer layer, int32 level, int32 x, int32 z ) const;
        uint32 findOwner( HousingPartLayer layer, int32 level, int32 x, int32 z ) const;
        /** @brief 배치가 덮는 칸에 @p owner 를 씁니다(0 은 비움). */
        void occupy( const HousingPlacement& placement, uint32 owner );

        /** @brief 검증하고 @p charge 와 @p materials 를 낸 뒤 넣습니다(놓기 · 치우기의 역). */
        HousingPlaceResult tryInsert( const HousingPlacement& placement, int64 charge, const ItemStackList& materials );
        /** @brief 받침을 보고 뺀 뒤 @p refund 와 @p materials 를 돌려줍니다(치우기 · 놓기의 역). */
        HousingPlaceResult tryRemove( uint32 placementID, int64 refund, const ItemStackList& materials );
        /** @brief 받침과 새 칸을 보고 옮깁니다. */
        HousingPlaceResult tryRelocate( uint32 placementID, const HousingTransform& transform );
        void               recordEdit( const Edit& edit );
        /** @brief 배치 @p from 을 @p to 로 바꿉니다. @p from 이 없으면 넣고, @p to 가 없으면 빼고, 둘 다 있으면 옮깁니다(되돌리기는 뒤 → 앞). */
        HousingPlaceResult applyEdit( const optional<HousingPlacement>& from, const optional<HousingPlacement>& to, int64 amount, const ItemStackList& materials );
        void               logBrokenPlacement( const HousingPlacement& placement, HousingPlaceResult result ) const;
        /** @brief 읽은 배치로 칸을 다시 채우며 모두 검증합니다. 어기는 배치가 있으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool rebuildOccupancy();
        /** @brief 땅과 칸 표를 확장 @p level 단계 크기로 맞춥니다. 땅을 차지하지 못하면 false 이고 그대로입니다. 칸은 다시 채우지 않습니다. */
        [[nodiscard]] bool resizeGrid( int32 level );
        /** @brief 읽거나 받은 배치 목록을 봅니다 — id 순서 · 다음 id, 카탈로그(지운 부품은 이어받은 부품으로 바꾼다), 판, 그리고 칸 규칙(`rebuildOccupancy`). */
        [[nodiscard]] bool validatePlacements();
        bool               canUndo() const { return _editCursor > 0; }
        bool               canRedo() const { return _editCursor < _listEdit.size(); }

    private:
        PROPERTY( CustomSave )
        HousingPlotDesc           _settings;
        const HousingPartCatalog* _pCatalog;
        Wallet*                   _pWallet;
        Inventory*                _pMaterialBag;
        PROPERTY( NoSave )
        LandBinding _land; ///< 빌린 공유 땅(없으면 단독 부지) — 상태에 싣지 않는다(땅은 판 상태가 싣는다)
        PROPERTY( RuntimeState )
        vector<HousingPlacement> _listPlacement{}; ///< id 오름차순. 세이브 · 네트워크 델타가 목록째 바꾸고(`applyPlacements`, 순서는 `validatePlacements` 가 본다) 하나씩 끼우는 곳은 `tryInsert` 뿐이라 `sw::map` 으로 옮겨도 읽는 개념이 줄지 않는다
        PROPERTY( NoSave )
        vector<uint32> _listCellOwner; ///< [층(바닥 · 구조물 · 가구)][층수][z][x] 의 배치 id(0 은 빈 칸)
        PROPERTY( NoSave )
        vector<uint32> _listLockedID;
        PROPERTY( NoSave )
        vector<Edit> _listEdit;
        PROPERTY( NoSave )
        uint32 _editCursor; ///< [0, 이것) 은 되돌릴 수 있고 [이것, 끝) 은 다시 할 수 있다
        PROPERTY( RuntimeState )
        IDAllocator<uint32> _placementIDAllocator{}; ///< 0 은 상태 코덱이 거절한다(`IDAllocator::serializeState`)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _expansionLevel{ 0 }; ///< 산 확장 단계 수
        PROPERTY( RuntimeState, Min = 0 )
        int32 _visitCount{ 0 };
        PROPERTY( NoSave )
        vector<uint64> _listVisitorID{}; ///< 이번에 연 동안 센 방문자
        PROPERTY( NoSave )
        uint32 _stateRevision{ 0 };
        PROPERTY( NoSave )
        uint32 _revision;
        PROPERTY( RuntimeState )
        uint8                  _bOpenToVisitors : 1; ///< 방문을 받는다
        [[maybe_unused]] uint8 _reserved        : 7;
    };
} // namespace sw
