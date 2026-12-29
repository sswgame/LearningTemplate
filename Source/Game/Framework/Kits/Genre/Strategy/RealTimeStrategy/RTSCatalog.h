/**
 * @file RTSCatalog.h
 * @brief RTS 의 데이터를 담습니다. 유닛, 건물, 자원마다 체력, 방어, 속도, 시야, 비용, 보급, 생산 시간, 공격, 일꾼 여부, 본진 여부, 생산처, 선행 건물을 가집니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 정의의 종류입니다. */
    ENUM()
    enum class RTSUnitType : uint8
    {
        Unit = 0, ///< 움직이는 정의이다
        Building, ///< 격자 셀을 막는다
        Resource, ///< 광물이나 가스이며 주인이 없다
        Research, ///< 건물이 연구하는 업그레이드 · 시대 발전이다. 판에 놓이지 않고 끝나면 플레이어에게 남는다
    };

    /** @brief 값 한 줄(`<Cost resource="Minerals" amount="400"/>`)입니다. 자원 id 는 `<Rules resources="…">` 가 선언한 지갑 통화입니다. */
    REFLECT()
    struct RTSResourceAmount
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _resource{};
        PROPERTY( Required, Min = 0 )
        int32 _amount{ 0 };
    };

    /** @brief 공격할 수 있는 대상입니다(`<Unit targets="Ground,Air">`). */
    ENUM()
    enum class RTSAttackTarget : uint8
    {
        Ground,
        Air,
    };

    /** @brief 유닛, 건물, 자원 정의 하나입니다. */
    REFLECT()
    struct RTSUnitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        hashed_string _producedBy{}; ///< 만드는 건물 id 이다(건물이면 짓는 일꾼 id)
        PROPERTY()
        hashed_string _requires{}; ///< 건설이 끝난 이 건물이 있어야 만들 수 있다(테크)
        PROPERTY( Min = 1.0 )
        float32 _hp{ 40.0f };
        PROPERTY( Min = 0.0 )
        float32 _armor{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 0.0f }; ///< 이동 속도(m/s)이다. 적지 않으면 움직이지 않는다(건물 · 자원)
        PROPERTY( Min = 0.1 )
        float32 _radius{ 0.4f };
        PROPERTY( Min = 0.0 )
        float32 _sight{ 8.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _buildTime{ Duration::fromSeconds( 15 ) };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 0.3f }; ///< 몸 가장자리 사이의 거리
        PROPERTY( Min = 0.05, Units = s )
        Duration _cooldown{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _gatherTime{ Duration::fromSeconds( 2.8 ) };
        PROPERTY( XMLForm = Repeated, Name = "Cost" )
        vector<RTSResourceAmount> _listCost{}; ///< 비면 공짜다
        PROPERTY( Name = "supply", Min = 0 )
        int32 _supplyCost{ 0 };
        PROPERTY( Name = "provides", Min = 0 )
        int32 _supplyProvided{ 0 };
        PROPERTY( Min = 1, Max = 8 )
        int32 _footprint{ 1 }; ///< 건물과 자원이 막는 셀 수(정사각형의 한 변)
        PROPERTY( Min = 1 )
        int32 _cargo{ 5 }; ///< 일꾼이 한 번에 나르는 양
        PROPERTY( Name = "amount", Min = 0 )
        int32 _resourceAmount{ 0 };
        PROPERTY()
        RTSUnitType _type{ RTSUnitType::Unit };
        PROPERTY( Name = "resource" )
        hashed_string _resource{}; ///< 자원 칸: 캐면 쌓이는 자원 id
        PROPERTY()
        bool _bNeedsExtractor{ false }; ///< 자원 칸: 그 위에 정제소를 지어야 캘 수 있다(가스 간헐천)
        PROPERTY()
        bool _bMarket{ false }; ///< 건물: 자원을 다른 자원으로 바꾼다(교역)
        PROPERTY()
        bool _bWorker{ false };
        PROPERTY()
        bool _bDepot{ false }; ///< 일꾼이 자원을 내려놓는 곳이다
        PROPERTY()
        bool _bAir{ false };
        PROPERTY()
        bool _bNaval{ false }; ///< 유닛: 물 위에서만 다닌다. 이 유닛을 만드는 건물은 물에 닿은 곳에만 짓는다
        PROPERTY( Name = "targets" )
        vector<RTSAttackTarget> _listTarget{ RTSAttackTarget::Ground }; ///< 적으면 그것만 공격한다. 읽기가 아래 두 깃발을 만든다
        bool                    _bTargetsGround{ true };
        bool                    _bTargetsAir{ false };
        PROPERTY()
        bool _bExtractor{ false }; ///< 가스 간헐천 위에 짓는다
        PROPERTY()
        hashed_string _faction{}; ///< 적었으면 그 진영만 만든다(비면 모두). 진영 id 와 같은 Research 는 그 진영의 시작 보너스다
        PROPERTY( Name = "affects" )
        vector<hashed_string> _listAffects{}; ///< Research 가 바꾸는 유닛 · 건물 id(비면 그 플레이어의 모든 것)
        PROPERTY( Min = 0.0 )
        float32 _damageBonus{ 0.0f }; ///< Research: 공격력에 더한다
        PROPERTY( Min = 0.0 )
        float32 _armorBonus{ 0.0f }; ///< Research: 방어력에 더한다
        PROPERTY( Min = 0.0 )
        float32 _rangeBonus{ 0.0f }; ///< Research: 사거리에 더한다
        PROPERTY( Min = 0.0 )
        float32 _sightBonus{ 0.0f }; ///< Research: 시야에 더한다
        PROPERTY( Min = 0.0 )
        float32 _speedBonus{ 0.0f }; ///< Research: 이동 속도에 더하는 비율(0.2 = 20% 빠름)
        PROPERTY()
        bool _bAge{ false }; ///< Research: 시대 발전이다. 끝낸 수가 플레이어의 시대이고, 다음 시대 유닛은 `requires` 로 이 id 를 적는다(AoE)
        PROPERTY()
        int32 _power{ 0 }; ///< 건물: 양수는 전력을 내고 음수는 쓴다(레드얼렛). 쓰는 건물은 전력이 모자라면 방어 · 충전이 멈춘다
        PROPERTY( Min = 0.0 )
        float32 _blastDamage{ 0.0f }; ///< 건물: 0 보다 크면 초무기다(충전 뒤 지점 하나를 친다. 방어 무시, 아군 포함)
        PROPERTY( Min = 0.0 )
        float32 _blastRadius{ 0.0f }; ///< 초무기의 폭발 반지름(칸)
        PROPERTY( Min = 0.1, Units = s )
        Duration _chargeTime{ Duration::fromSeconds( 90 ) }; ///< 초무기 충전 시간(전장에 알린다)

        PROPERTY()
        bool _bHero{ false }; ///< 플레이어마다 하나만(살아 있거나 생산 중) 만든다
        PROPERTY( Min = 0.0 )
        float32 _auraRadius{ 0.0f }; ///< 영웅: 이 반지름 안 아군의 피해가 오른다
        PROPERTY( Min = 0.0 )
        float32 _auraDamageBonus{ 0.0f }; ///< 영웅: 피해 비율 가산

        PROPERTY( Name = "garrison", Min = 0 )
        int32 _garrisonCapacity{ 0 }; ///< 건물 · 수송 유닛: 안에 태우는 보병 수
        PROPERTY()
        bool _bInfantry{ false }; ///< 건물 · 수송에 탈 수 있다
        PROPERTY()
        bool _bWall{ false }; ///< 성벽 · 성문: 승패와 AI 의 마지막 소탕에 세지 않고, 자동 목표에서 가장 뒤다
        PROPERTY()
        bool _bGate{ false }; ///< 성문: 열면 걸을 수 있다(양쪽 모두)
        PROPERTY()
        bool _bCapturer{ false }; ///< 보병: 적 건물에 들어가면 그 건물을 빼앗고 사라진다(공병)
        PROPERTY()
        bool _bSpy{ false }; ///< 보병: 적 본진에서 자원을 훔치고, 다른 건물이면 전력을 끊고 사라진다(첩보)

        bool isSuperweapon() const { return _blastDamage > 0.0f; }
        bool canAttack() const { return _damage > 0.0f; }
        bool isMobile() const { return _type == RTSUnitType::Unit; }
    };

    /**
     * @brief 규칙의 수치입니다. 시간 단위는 게임 초입니다.
     * @details 규칙 자산이다 — 유닛 카탈로그의 `<Rules …/>` 한 줄이 모든 칸을 적는다(`Required`, 없으면 카탈로그 로드가 실패한다). 월드는 카탈로그에서만 받으므로
     *          게임이 C++ 기본값(`RTSRules{}`)으로 판을 열 길이 없다(감사 K-4, Lyra `ULyraExperienceDefinition` · 유니티 `ScriptableObject` 와 같은 자리).
     *          범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 읽기가 그 줄을 넣지 않는 오류로 거절한다. 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API RTSRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.001, Max = 1.0 )
        float32 _fixedStep{}; ///< 시뮬레이션 한 걸음의 길이(20 Hz, 스타크래프트의 게임 틱과 비슷하다)
        PROPERTY( Required, Min = 0.0 )
        float32 _minimumDamage{}; ///< 방어가 높아도 최소한 이만큼은 피해가 들어간다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _repathInterval{}; ///< 움직이는 목표를 쫓을 때 경로를 다시 구하는 간격
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _visionInterval{}; ///< 안개를 다시 칠하는 간격
        PROPERTY( Required, Min = 0.0 )
        float32 _interactSlack{}; ///< 채취, 건설, 반납에서 닿았다고 보는 가장자리 거리
        PROPERTY( Required, Min = 0.0 )
        float32 _resourceSearchRadius{}; ///< 광물이 바닥났을 때 대신할 광물을 찾는 반경
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _constructionStartRatio{}; ///< 건설을 시작한 건물이 처음 가지는 체력 비율
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _underAttackCooldown{}; ///< "공격받고 있다" 알림의 간격(플레이어마다 적용)
        PROPERTY( Required, Min = 0.0 )
        float32 _autoTargetLeashScale{}; ///< 자동으로 고른 목표가 시야의 이 배율보다 멀어지면 놓는다(명령한 목표는 끝까지 쫓는다)
        PROPERTY( Required, Min = 1 )
        int32 _productionQueueMax{};
        PROPERTY( Required, Min = 1 )
        int32 _flowFieldGroupSize{}; ///< 이 수 이상을 한 곳으로 보내면 A* 대신 흐름장 하나를 쓴다
        PROPERTY( Required, Min = 1 )
        int32 _bucketSize{}; ///< 이웃 탐색 버킷의 한 변 길이(셀 수)
        PROPERTY( Required, Name = "resources" )
        vector<hashed_string> _listResource{}; ///< 판의 자원(지갑 통화). 첫 줄이 기본 자원(시작 자원 · AI 채취)이다
        PROPERTY( Min = 0 )
        int32 _tradeSellAmount{ 0 }; ///< 교역 한 번에 파는 양(0 은 교역 없음)
        PROPERTY( Min = 0 )
        int32 _tradeBuyAmount{ 0 }; ///< 교역 한 번에 받는 양
        PROPERTY( Min = 0 )
        int32 _veteranKills{ 0 }; ///< 진급 한 단계에 드는 처치 수(0 은 진급 없음)
        PROPERTY( Min = 0 )
        int32 _veteranMaxRank{ 0 }; ///< 최고 계급
        PROPERTY( Min = 0.0 )
        float32 _veteranDamageBonus{ 0.0f }; ///< 계급 하나마다 늘어나는 피해 비율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _lowPowerProductionScale{ 1.0f }; ///< 전력이 모자랄 때 생산 · 연구 속도의 배율(1 은 영향 없음)
        PROPERTY( Min = 0.5 )
        float32 _formationSpacing{ 1.2f }; ///< 대형 자리 사이 거리(칸)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _spyStealRatio{ 0.5f }; ///< 첩보원이 적 본진에서 훔치는 광물 · 가스 비율
        PROPERTY( Min = 0.0, Units = s )
        Duration _spyBlackoutDuration{ Duration::fromSeconds( 30 ) }; ///< 첩보원이 끊은 전력이 돌아오기까지
        PROPERTY( Min = 0.0, Max = 2.0, Units = s )
        Duration _autoTargetInterval{}; ///< 목표가 없는 유닛이 둘레의 적을 찾는 간격(0 은 걸음마다). 유닛마다 다른 걸음에 찾아 한 걸음에 몰리지 않는다

        bool hasResource( const hashed_string& resource ) const
        {
            for ( const hashed_string& known : _listResource )
            {
                if ( known == resource )
                    return true;
            }
            return false;
        }

        /** @brief 처치 수 @p kills 의 계급(0 = 신병)입니다. 레드얼렛의 진급과 같고, 값은 처치 수에서 바로 나오므로 따로 저장하지 않는다. */
        int32 computeVeteranRank( int32 kills ) const
        {
            if ( _veteranKills <= 0 )
                return 0;
            const int32 rank = kills / _veteranKills;
            return rank < _veteranMaxRank ? rank : _veteranMaxRank;
        }
    };

    /** @brief `<RTSCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct RTSCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _supplyMax{ 200 }; ///< 보급 상한
    };

    /**
     * @class RTSCatalog
     * @brief `<RTSCatalog supplyMax="200"><Rules fixedStep="0.05" .../><Unit id="worker" type="Unit" hp="45" .../></RTSCatalog>` 를 읽습니다. `<Rules>` 는 꼭 한 줄이다. 키는 `Content/game/hub/resource/definitions/star_skirmish/star_skirmish.rtsunits.xml` 입니다.
     */
    class SW_KIT_API RTSCatalog : public GameCatalog<RTSUnitDef, XMLCatalog<RTSCatalog>>
    {
        friend class XMLCatalog<RTSCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "rtsunits";
        /** @brief 이 데이터 종류입니다(등록은 `RTSCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<RTSCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        RTSCatalog();

        /** @brief @p producerID 가 만드는(짓는) 정의를 읽은 순서대로 모읍니다. */
        void  findProducts( const hashed_string& producerID, vector<const RTSUnitDef*>& outListDef ) const;
        int32 getSupplyMax() const { return _supplyMax; }
        /** @brief 규칙(`<Rules>`)입니다. 로드에 성공한 카탈로그는 반드시 한 줄을 가진다. */
        const RTSRules& getRules() const { return _rules; }

        /** @brief @p buildingID 가 해상 유닛을 뽑는 건물이면 true 입니다 — 물가에만 놓는다(판 · 지도 편집이 같은 규칙). */
        [[nodiscard]] bool needsCoast( const hashed_string& buildingID ) const
        {
            for ( const RTSUnitDef& def : getAll() )
            {
                if ( def._bNaval && def._producedBy == buildingID )
                    return true;
            }
            return false;
        }

        /** @brief 움직이는 유닛의 가장 큰 몸 반지름입니다. */
        [[nodiscard]] float32 computeMaxMobileRadius() const
        {
            float32 radius = 0.0f;
            for ( const RTSUnitDef& def : getAll() )
            {
                if ( def.isMobile() && radius < def._radius )
                    radius = def._radius;
            }
            return radius;
        }

    private:
        static constexpr const utf8* kXMLRootName = "RTSCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Unit>` 하나를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadUnit( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<RTSCatalog> _elementRows{};
        RTSRules                        _rules{ _elementRows.addRequired<&RTSCatalog::_rules>( "Rules" ) }; ///< 규칙만 적은 파일은 유닛이 없어 읽기 실패다. 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다
        int32                           _supplyMax;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<RTSCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, RTSCatalog );
} // namespace sw
