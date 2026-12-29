/**
 * @file WeaponCatalog.h
 * @brief 총 한 자루의 정의(*.weapons.xml)와 상태를 정의합니다.
 * @details 무기는 쏘는 법(연사 간격, 탄창, 재장전, 퍼짐, 반동, 알 수)과 그 소리(발사, 재장전, 빈 탄창)만 가진다. 날아가는 것(피해, 사거리, 탄속, 감쇠)은 탄 정의(`ProjectileDef`, *.projectiles.xml)이고,
 *          무기는 받는 탄을 태그 조건(`accepts`)으로, 기본 탄을 id(`projectile`)로, 탄 값에 얹는 배율을 `<Modifier>` 로 적는다. 장전한 조합은 `ResolvedShot` 하나로 든다.
 *          장르와 무관하며 1인칭 슈터, 배틀로얄, 서부극, 기체 액션이 같은 정의와 상태를 쓴다. 키트끼리는 링크하지 않으므로 기반에 둔다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Math/Ray.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class GameSoundQueue;
    struct ItemDef;
    class ValidationContext;
    class WorldSeed;
    class XMLNode;

    /** @brief 반동 패턴의 한 발(`<Recoil pitch="0.6" yaw="0.1"/>`, 도)입니다. 양의 요는 오른쪽이다. */
    REFLECT()
    struct SW_GAME_API WeaponRecoilStep
    {
        REFLECT_BODY();

        PROPERTY()
        Radians _pitch{};
        PROPERTY()
        Radians _yaw{};
    };

    /**
     * @brief 부착물 한 종류(`<Attachment id="suppressor" slot="Muzzle" fits="tag(Ammo.Rifle)" recoilScale="0.85"><Modifier .../></Attachment>`)입니다.
     * @details 같은 `_slot` 은 하나만 붙는다. 배율은 무기 값에 곱하고 `<Modifier>` 는 탄 값에 얹는다(타르코프 · 배틀필드의 부착물 슬롯).
     */
    REFLECT()
    struct SW_GAME_API WeaponAttachmentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _slot{}; ///< 자리 이름(Optic, Muzzle, Grip, Magazine …)
        PROPERTY()
        string _fits{}; ///< 붙는 총의 기본 탄 태그 조건식(`WeaponDef::_accepts` 와 같은 문법). 비면 모든 총
        PROPERTY()
        hashed_string _fireSound{}; ///< 발사 소리를 바꾼다(소음기). 비면 무기 소리 그대로
        PROPERTY( Min = 0.0 )
        float32 _spreadScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _recoilScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _adsTimeScale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _swayScale{ 1.0f };
        PROPERTY( Min = 0.01 )
        float32 _reloadScale{ 1.0f };
        PROPERTY( Min = 0 )
        int32 _magazineBonus{ 0 };
        PROPERTY( Min = 0.0 )
        float32 _noiseScale{ 1.0f }; ///< 총성 반경 배율(소음기)
        PROPERTY( Min = 0.0 )
        float32 _restedSwayScale{ 1.0f }; ///< 거치(엄폐물에 기댐) 때의 흔들림 배율에 곱한다(양각대)
        PROPERTY( Min = 0.0 )
        float32 _restedRecoilScale{ 1.0f }; ///< 거치 때의 반동 배율에 곱한다
        PROPERTY()
        uint8 _bAutoZero : 1; ///< 표적 거리에 맞춰 영점을 잡는다(조준경). 총에 영점 눈금(`WeaponDef::_zeroStep`)이 있을 때만 듣는다

        ConditionExpr _fitsExpr;
        PROPERTY( RepeatedElement, Name = "Modifier" )
        vector<ShotModifierDef> _listModifier{};

        WeaponAttachmentDef();
        /** @brief `_fits` 를 컴파일합니다. 틀린 식이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool compileFits( string_view sourceName );
    };

    /**
     * @brief 총 한 종류입니다. 각도는 도, 시간은 초입니다.
     * @details 퍼짐은 쏠 때마다 `_spreadPerShot` 만큼 커지고(상한은 `_maxSpread`), 쏘지 않으면 초당 `_spreadRecovery` 만큼 `_minSpread` 로 돌아온다.
     *          탄 값은 탄 정의 → 이 무기의 `<Modifier>` → 부착물 수정자 순서로 얹는다(`ResolvedShot::resolve`).
     */
    REFLECT()
    struct SW_GAME_API WeaponDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "ammo" )
        CatalogKey<ItemDef> _ammoID{}; ///< 예비탄으로 쓰는 아이템 id. 인벤토리와 연결하는 게임이 읽는다. 비면 무기 자체 예비탄을 쓴다. 세이브의 탄 id 는 이 칸을 그대로 잇는다
        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _itemID{}; ///< 이 무기를 나타내는 장비 아이템 id. 표시 이름과 외형은 그 아이템이 정한다(이름을 무기 표에 또 적지 않는다). 아이템 표를 쓰지 않는 게임은 비운다
        PROPERTY( Name = "projectile", Required )
        CatalogKey<ProjectileDef> _projectileID{}; ///< 기본으로 장전하는 탄(`ProjectileCatalog` 의 id)
        PROPERTY()
        string _accepts{}; ///< 받는 탄의 태그 조건식(`tag(Ammo.Rifle) || tag(Ammo.Pistol)`). 그냥 이름은 읽기 오류다. 비면 모든 탄을 받는다
        PROPERTY()
        string _name{}; ///< 로그용 이름. 데이터에 `name` 이 없으면 id 다
        PROPERTY()
        hashed_string _fireSound{}; ///< 쏠 때의 사운드 이벤트(`*.audioevents.xml`). 비면 소리가 없다(아래도). `WeaponState::queueSound` 가 낸다
        PROPERTY()
        hashed_string _reloadSound{}; ///< 재장전을 시작할 때
        PROPERTY()
        hashed_string _emptySound{}; ///< 탄창도 예비탄도 없는 총의 방아쇠를 새로 당겼을 때
        PROPERTY( Min = 0.01, Units = s )
        Duration _fireInterval{ Duration::fromSeconds( 0.1 ) }; ///< 발사 사이 최소 간격
        PROPERTY( Min = 0.0, Units = s )
        Duration _reloadTime{ Duration::fromSeconds( 1.8 ) };
        PROPERTY( Min = 0.0 )
        Radians _minSpread{ Radians::fromDegrees( 0.5f ) }; ///< 가만히 쏠 때의 원뿔 반각. 데이터 · 범위는 도다(`Radians`)
        PROPERTY( Min = "_minSpread" )
        Radians _maxSpread{ Radians::fromDegrees( 4.0f ) };
        PROPERTY( Min = 0.0 )
        Radians _spreadPerShot{ Radians::fromDegrees( 0.6f ) };
        PROPERTY( Min = 0.0 )
        Radians _spreadRecovery{ Radians::fromDegrees( 6.0f ) }; ///< 초당 줄어드는 퍼짐(각속도 — 데이터는 도/초)
        PROPERTY()
        Radians _recoilPitch{ Radians::fromDegrees( 0.6f ) }; ///< 한 발의 반동(위로)
        PROPERTY( Min = 1 )
        int32 _magazineSize{ 30 };
        PROPERTY( Min = 0 )
        int32 _maxReserveAmmo{ 180 };
        PROPERTY( Min = 1 )
        int32 _pelletCount{ 1 }; ///< 한 번에 나가는 알 수(산탄)

        // 정조준 · 숨 참기 · 영점
        PROPERTY( Min = 0.0, Units = s )
        Duration _adsTime{ Duration::fromSeconds( 0.2 ) }; ///< 정조준이 다 되는 시간
        PROPERTY( Min = 0.0 )
        float32 _adsSpreadScale{ 1.0f }; ///< 정조준을 다 했을 때의 퍼짐 배율
        PROPERTY( Min = 0.0 )
        Radians _swayAngle{}; ///< 정조준 때 조준선이 흔들리는 폭(저격총). 0 이면 흔들리지 않는다
        PROPERTY( Min = 0.0, Units = m )
        float32 _zeroStep{ 0.0f }; ///< 영점 거리 한 칸. 0 이면 영점을 못 바꾼다
        PROPERTY( Min = "_zeroStep", Units = m )
        float32 _zeroMax{ 0.0f };

        // 거치 · 총성 · 제압
        PROPERTY( Min = 0.0 )
        float32 _restedSwayScale{ 0.6f }; ///< 엄폐물에 총을 올려 둔 조준의 흔들림 배율(샌드백 거치)
        PROPERTY( Min = 0.0 )
        float32 _restedRecoilScale{ 0.7f }; ///< 거치 때의 반동 배율
        PROPERTY( Min = 0.0, Units = m )
        float32 _noiseRadius{ 40.0f }; ///< 총성이 AI 청각에 들리는 반경
        PROPERTY( Min = 0.0, Units = m )
        float32 _suppressRadius{ 0.0f }; ///< 탄이 이 거리 안을 스쳐 지나간 적은 제압된다(배틀필드). 0 이면 제압하지 않는다

        PROPERTY( Min = 0.0, Units = s )
        Duration _recoilReset{ Duration::fromSeconds( 0.3 ) }; ///< 쏘기를 이만큼 쉬면 반동 패턴이 처음으로 돌아간다

        // 재장전(기어스 액티브 리로드, 콜 오브 듀티의 빈 탄창 재장전 · 약실 한 발)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _activeReloadBegin{ 0.0f }; ///< 때맞춘 장전의 성공 구간 시작(재장전 진행 비율)
        PROPERTY( Min = "_activeReloadBegin", Max = 1.0 )
        float32 _activeReloadEnd{ 0.0f }; ///< 성공 구간 끝. 0 이면 때맞춘 장전이 없다
        PROPERTY( Min = 0.0, Units = s )
        Duration _activeReloadPenalty{ Duration::fromSeconds( 1.0 ) }; ///< 구간 밖에서 누르면 더 걸리는 시간(걸림)
        PROPERTY( Min = 0.0, Units = s )
        Duration _emptyReloadTime{}; ///< 빈 탄창의 재장전 시간. 0 이면 `_reloadTime`

        // 과열(배틀필드 거치 화기) · 블라인드 파이어(기어스)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _heatPerShot{ 0.0f }; ///< 한 발의 열. 1 이 차면 식을 때까지 못 쏜다. 0 이면 과열이 없다
        PROPERTY( Min = 0.0 )
        float32 _coolRate{ 0.5f }; ///< 초당 식는 양
        PROPERTY( Min = 0.0 )
        float32 _blindSpreadScale{ 3.0f }; ///< 엄폐물 뒤에서 조준 없이 쏠 때의 퍼짐 배율

        PROPERTY()
        uint8 _bAutomatic : 1; ///< 누르고 있으면 계속 쏜다(아니면 누를 때마다 한 발)
        PROPERTY()
        uint8 _bTwoHanded : 1; ///< 두 손으로 든다(소총 · 산탄총) — 몸이 두 손 조준 · 사격 자세를 고른다(언리얼 Lyra 의 무기별 애니메이션 층과 같은 자리)
        PROPERTY()
        uint8 _bChambered : 1; ///< 탄이 남은 채 재장전하면 약실에 한 발이 더 남는다

        ConditionExpr _acceptsExpr; ///< `_accepts` 를 읽을 때 컴파일한 것
        PROPERTY( RepeatedElement, Name = "Modifier" )
        vector<ShotModifierDef> _listModifier{}; ///< `<Modifier>` 줄 — 탄 값에 이 무기가 얹는 배율 · 합
        PROPERTY( RepeatedElement, Name = "Recoil" )
        vector<WeaponRecoilStep> _listRecoil{}; ///< `<Recoil>` 줄 — 발마다의 반동. 비면 `_recoilPitch` 와 좌우 번갈아
        /// `<TriggerEffect trigger="Right" mode="Weapon" …/>` 줄 — 이 총을 든 사람의 패드 방아쇠에 거는 적응형 효과(방아쇠마다 한 줄까지). 없으면 효과가 없다.
        /// 거는 것은 총을 든 화면 쪽이다(`InputSubsystem::claimTriggerEffects`). 무기 상태 · 서버는 읽지 않는다.
        PROPERTY( RepeatedElement, Name = "TriggerEffect" )
        vector<TriggerEffectDef> _listTriggerEffect{};

        WeaponDef();

        /** @brief 방아쇠 @p trigger 에 거는 효과입니다. 그 방아쇠의 줄이 없으면 꺼진 효과입니다. */
        GamepadTriggerEffect getTriggerEffect( GamepadTrigger trigger ) const;

        /** @brief @p from ~ @p to 로 날아간 탄이 @p target 을 제압할 만큼(`_suppressRadius` 안) 스쳤으면 true 입니다. */
        bool isSuppressing( const float3& from, const float3& to, const float3& target ) const;
        /** @brief 받는 탄 조건(`_accepts`)을 컴파일합니다. 틀린 식이면 오류를 남기고 false 입니다. 코드로 짓는 정의(테스트)도 `_accepts` 를 고친 뒤 부릅니다. */
        [[nodiscard]] bool compileAccepts( string_view sourceName );
        /** @brief 이 무기가 탄 @p projectile 을 받는지 나타냅니다(탄 태그에 대한 `_accepts`). */
        bool canAccept( const ProjectileDef& projectile ) const;
    };

    /** @brief 무기가 가리키는 아이템 id 하나입니다(`tryGetUnknownItems` 의 결과). */
    struct WeaponItemReference
    {
        hashed_string _weaponID{};
        hashed_string _itemID{};
        const utf8*   _pField{ "" }; ///< 가리킨 속성 이름("item" 또는 "ammo")
    };

    /**
     * @brief `<WeaponCatalog><Weapon id="rifle" projectile="rifle_round" accepts="tag(Ammo.Rifle)" fireInterval="0.1" ...><Modifier field="Damage" value="1.1"/></Weapon></WeaponCatalog>` 를 읽습니다.
     * @details 속성 이름은 필드 이름에서 `_` 를 뺀 것입니다. 항목은 `_base` 로 다른 무기를 물려받고 `<Modifier>` 는 `field`, `<TriggerEffect>` 는 `trigger` 가 열쇠다(`data_catalog_inheritance.xml`).
     */
    class SW_GAME_API WeaponCatalog : public GameCatalog<WeaponDef, XMLCatalog<WeaponCatalog>>
    {
        friend class XMLCatalog<WeaponCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "weapons";
        /** @brief 이 데이터 종류입니다(등록은 `WeaponCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 공유 캐시의 종류 이름이 이 정의의 이름이다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        WeaponCatalog();

        /**
         * @brief 무기가 가리키는 아이템 id(`item` · `ammo`) 가운데 @p items 에 없는 것을 @p outListUnknown 에 담고, 모두 있으면 true 를 반환합니다.
         * @details 두 필드는 이름 없이 id 만 들고 있어 오타가 로드에서는 드러나지 않는다. 아이템 표(`find( id )` 가 null 을 돌려주는 카탈로그)를 읽은 뒤 게임이 한 번 부르고,
         *          비어 있지 않은 목록이면 오류로 남기고 멈춘다. 아이템 표는 위층(Gameplay)이라 형식을 템플릿으로 받는다.
         */
        template <typename TItemCatalog>
        [[nodiscard]] bool tryGetUnknownItems( const TItemCatalog& items, vector<WeaponItemReference>& outListUnknown ) const
        {
            outListUnknown.clear();
            for ( const WeaponDef& weapon : getAll() )
            {
                if ( weapon._itemID.empty() == false && items.find( weapon._itemID.key() ) == nullptr )
                    outListUnknown.push_back( WeaponItemReference{ weapon._id, weapon._itemID.key(), "item" } );
                if ( weapon._ammoID.empty() == false && items.find( weapon._ammoID.key() ) == nullptr )
                    outListUnknown.push_back( WeaponItemReference{ weapon._id, weapon._ammoID.key(), "ammo" } );
            }
            return outListUnknown.empty();
        }
        /**
         * @brief 무기마다 기본 탄(`projectile`)이 @p projectiles 에 있고 그 무기가 받는 탄(`accepts`)인지 봅니다. 아니면 무기마다 오류를 남기고 false 입니다.
         * @details 두 카탈로그는 따로 읽으므로 둘 다 읽은 뒤 게임이 한 번 부른다. 틀리면 게임을 띄우지 않는다(쏘려 해도 말없이 탄이 없는 무기를 만들지 않는다).
         */
        [[nodiscard]] bool validateProjectiles( const ProjectileCatalog& projectiles ) const;

        /** @brief 부착물 @p id 의 정의입니다. 없으면 nullptr 입니다. */
        const WeaponAttachmentDef* findAttachment( const hashed_string& id ) const;

    private:
        static constexpr const utf8* kXMLRootName = "WeaponCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadWeapon( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadAttachment( const XMLNode& node, ValidationContext& context );

    private:
        vector<WeaponAttachmentDef> _listAttachment;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<WeaponCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, WeaponCatalog );

    /** @brief 방아쇠를 당긴 결과입니다. */
    ENUM()
    enum class WeaponFireResult : uint8
    {
        Fired = 0,     ///< 쐈다(`WeaponShot` 에 광선이 있다)
        Cooling,       ///< 연사 간격이 아직 안 지났다
        Reloading,     ///< 재장전 중
        EmptyMagazine, ///< 탄창이 비었다(예비탄이 있으면 재장전을 시작한다)
        OutOfAmmo,     ///< 탄창도 예비탄도 없다
        SemiAutoHeld,  ///< 반자동인데 방아쇠를 떼지 않았다
        Overheated,    ///< 과열해 식기를 기다린다
    };

    /** @brief 재장전 버튼을 누른 결과입니다. */
    ENUM()
    enum class WeaponReloadResult : uint8
    {
        Ignored = 0, ///< 할 일이 없다(가득, 예비탄 없음, 이미 한 번 눌렀다)
        Started,     ///< 재장전을 시작했다
        Perfect,     ///< 구간 안에서 눌러 바로 끝났다
        Jammed,      ///< 구간 밖에서 눌러 걸렸다(시간이 더 걸린다)
    };

    /** @brief 한 번 쏜 결과입니다. 알마다의 광선과 조준에 더할 반동을 담습니다. */
    struct WeaponShot
    {
        vector<Ray> _listRay{};
        Radians     _spreadAtFire{}; ///< 이번 발사의 퍼짐(원뿔 반각)
        Radians     _recoilPitch{};  ///< 이번 발의 반동(위로)
        Radians     _recoilYaw{};    ///< 이번 발의 반동(오른쪽)
    };

    /**
     * @class WeaponState
     * @brief 총 한 자루의 상태입니다. 탄창, 예비탄, 연사 쿨다운, 재장전, 퍼짐, 장전한 탄의 조합(`ResolvedShot`)을 담습니다.
     * @details 시간은 `update` 로만 흐르므로 테스트나 일시정지에서는 그대로 멈춘다.
     *          퍼짐 난수는 상태가 보관하므로, 시드가 같으면 같은 탄이 나간다.
     *          연사에서는 쿨다운이 프레임 안에서 0 을 지나친 시간(늦음)을 다음 발 간격에서 빼므로 연사 속도가 fps 와 무관하다.
     *          `pullTrigger` 한 번에 한 발이고, 다음 발로 넘기는 시간은 한 간격까지이다. 그래서 fps 가 1 / 간격보다 낮으면 프레임마다 한 발로 떨어진다.
     *          멈춘 프레임 뒤에 몰아서 쏘지 않으며, CS 의 "한 틱 안의 늦음만 이어 준다"와 같은 규칙이다.
     *          쉬다가 당긴 첫 발은 쉰 시간을 이어 주지 않는다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API WeaponState
    {
    public:
        REFLECT_BODY();

        WeaponState();

        /**
         * @brief 총을 들고 탄 @p projectile 을 장전해 탄창을 채웁니다. 예비탄은 @p reserveAmmo, 탄 퍼짐의 씨앗은 @p spreadSeed 입니다.
         * @return 무기가 그 탄을 받지 않으면(`WeaponDef::canAccept`) 오류를 남기고 false 이며 상태는 그대로입니다.
         */
        [[nodiscard]] bool equip( const WeaponDef& weapon, const ProjectileDef& projectile, int32 reserveAmmo, WorldSeed spreadSeed );
        /**
         * @brief 되살린 총 · 무기 표가 다시 읽힌 총에 무기 정의 · 탄 · 부착물을 다시 묶습니다. 탄창 · 예비탄 · 쿨다운 · 재장전 · 난수 · 퍼짐은 그대로이고, 탄창이 작아졌으면 넘는 탄만 예비탄으로 돌아갑니다. 부착물은 `getAttachmentIDs` 의 정의를 넘긴다.
         * @details 오브젝트 스냅숏(리플레이 키 · 세이브)은 상태 칸만 싣고 정의는 데이터라 싣지 않는다. 그래서 되살린 주인이 `equip` 대신 이것을 부른다.
         * @return 무기가 그 탄을 받지 않으면 `equip` 과 같이 오류를 남기고 false 이며 상태는 그대로입니다.
         */
        [[nodiscard]] bool replaceDefinition( const WeaponDef& weapon, const ProjectileDef& projectile, const vector<WeaponAttachmentDef>& listAttachment = {} );
        /**
         * @brief 탄을 바꿔 조합을 다시 계산합니다(탄창 · 쿨다운 · 부착물은 그대로). 장전이 바뀔 때 한 번 부르고, 쏠 때는 든 결과를 씁니다.
         * @return 무기가 그 탄을 받지 않으면 오류를 남기고 false 이며 조합은 그대로입니다.
         */
        [[nodiscard]] bool loadProjectile( const ProjectileDef& projectile );
        /**
         * @brief 부착물을 붙입니다. 같은 자리의 것은 바꿔 끼웁니다. 탄창이 작아지면 넘는 탄은 예비탄으로 돌아간다.
         * @return 이 총에 맞지 않으면(`_fits`) false 이며 그대로입니다.
         */
        [[nodiscard]] bool attach( const WeaponAttachmentDef& attachment );
        /**
         * @brief 재장전 버튼입니다. 재장전 중이면 때맞춘 장전을 한 번 시도하고(`_activeReloadBegin.._End`), 아니면 재장전을 시작합니다.
         */
        WeaponReloadResult pressReload();
        /** @brief 영점 거리를 다음 칸으로 바꿉니다. 끝 칸 다음은 첫 칸입니다. 영점이 없는 총은 false 입니다. */
        bool cycleZero();
        /** @brief 시간을 흘립니다. 쿨다운, 재장전, 퍼짐 회복이 진행됩니다. */
        void update( GameSeconds frameTime );
        /**
         * @brief 방아쇠를 당깁니다(누른 동안 매 프레임). 쏘면 @p outShot 에 알마다 광선을 채웁니다.
         * @param bTriggerJustPressed 이번 프레임에 눌렀는지 나타낸다. 반자동 총은 이때만 쏜다.
         * @param spreadScale 이번 발사의 퍼짐 배율(정조준, 블라인드 파이어)
         */
        WeaponFireResult pullTrigger( const Ray& aim, bool bTriggerJustPressed, WeaponShot& outShot, float32 spreadScale = 1.0f );
        /** @brief 재장전을 시작합니다. 이미 가득이거나 예비탄이 없거나 재장전 중이면 false 입니다. */
        [[nodiscard]] bool startReload();
        /** @brief 재장전을 끊습니다. 탄은 옮기지 않아 처음부터 다시 해야 합니다. 총을 바꿔 드는 쪽이 넣는 총에 부릅니다(상용 FPS 의 교체 캔슬). */
        void cancelReload() { _reload.clear(); }
        /** @brief 예비탄을 상한까지 더합니다. */
        void addReserveAmmo( int32 amount );
        /**
         * @brief 지난번 부른 뒤 이 총에 생긴 일(발사 · 재장전 시작 · 빈 방아쇠)의 무기 표 소리를 @p inoutQueue 에 쌓습니다. @p position 이 있으면 그 자리(로컬)에서, 없으면 2D 다.
         * @details 어느 소리인지는 무기 표가, 언제인지는 이 상태가 정한다 — 쓰는 쪽은 걸음 · 틱 끝에 한 번 부르기만 한다(부르지 않는 서버 · 모의실험은 소리가 없다).
         */
        void queueSound( GameSoundQueue& inoutQueue, const optional<float3>& position = nullopt );

        const WeaponDef&    getDef() const { return _def; }
        const ResolvedShot& getShot() const { return _shot; }
        int32               getMagazineAmmo() const { return _magazineAmmo; }
        int32               getReserveAmmo() const { return _reserveAmmo; }
        Radians             getCurrentSpread() const { return Radians::fromRadians( _currentSpread ); }
        bool                isReloading() const { return _reload.isActive(); }
        /** @brief 연사 쿨다운이 남았으면 true 입니다(다음 발까지 기다린다). */
        bool isCoolingDown() const { return _cooldown.isActive(); }
        /** @brief 탄창에 들어가는 탄 수입니다. 약실 한 발(`_bChambered`)은 탄이 남아 있을 때만 셉니다. */
        int32 getCapacity() const { return _def._magazineSize + ( _def._bChambered == SW_TRUE && _magazineAmmo > 0 ? 1 : 0 ); }
        /** @brief 재장전 진행 비율(0..1)입니다. 재장전 중이 아니면 0 입니다. */
        float32                      getReloadProgress() const;
        float32                      getHeat() const { return _heat; }
        float32                      getZeroDistance() const { return _zeroDistance; }
        const vector<hashed_string>& getAttachmentIDs() const { return _listAttachmentID; }

        /** @brief 읽기 전에 쌓인 소리를 버립니다. `queueSound` 와 상태를 읽은 뒤 처리기가 부른다. */
        void discardQueuedSound();

        /**
         * @brief 상태 칸(무기 정의 id, 장전한 탄 id, 탄창, 예비탄, 난수, 쿨다운, 장전, 퍼짐)을 씁니다. 정의와 조합은 `equip` · `loadProjectile` 의 것이라 id 만 싣습니다.
         *        `writeState` 의 바이트로 상태를 바꿉니다. 바이트가 깨졌거나 지금 무기 · 탄과 id 가 다르면(`validateRead`) false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /**
         * @brief 읽기 검사입니다. 정의가 묶였으면 읽은 무기 · 탄 id 가 지금 것과 같아야 한다. 무기를 칸으로 든 형식의 상태 읽기도 이 검사를 탄다.
         * @details 정의가 없는 총(빈 id)은 id 만 받는다 — 오브젝트 스냅숏으로 되살린 주인은 읽은 뒤에 정의를 묶는다(`replaceDefinition`).
         */
        void validateRead( ValidationContext& context ) const;

    private:
        /** @brief `_baseDef` 에 부착물 배율을 얹은 `_def` 와 탄 조합을 다시 만듭니다. */
        void rebuild( const ProjectileDef& projectile );
        /** @brief 재장전이 끝난 것처럼 예비탄에서 빈 만큼 옮깁니다. */
        void finishReload();

    private:
        // 상태는 모두 리플렉션 상태 칸이라 상태 바이트와 오브젝트 스냅숏 · 상태 해시가 같은 칸을 싣는다(주인 컴포넌트의 상태 칸으로 들어가도 쿨다운이 빠지지 않는다).
        // 정의와 조합은 데이터라 싣지 않고, 묶은 id 만 싣는다(언리얼 Lyra 의 무기 인스턴스가 정의 클래스를 참조로 드는 자리).
        PROPERTY( Transient )
        WeaponDef _def; ///< 부착물 배율을 얹은 값
        PROPERTY( Transient )
        WeaponDef _baseDef; ///< 데이터 그대로의 정의
        PROPERTY( Transient )
        ResolvedShot _shot;
        PROPERTY( Transient )
        ProjectileDef _baseProjectile; ///< 부착물을 바꿀 때 조합을 다시 만드는 탄 정의
        PROPERTY( Transient )
        vector<WeaponAttachmentDef> _listAttachment; ///< `_listAttachmentID` 로 다시 묶는 정의
        PROPERTY( RuntimeState )
        vector<hashed_string> _listAttachmentID{};
        PROPERTY( RuntimeState )
        Countdown _recoilWindow{}; ///< 남아 있는 동안은 반동 패턴이 이어진다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _recoilIndex{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _reloadLength{ 0.0f }; ///< 지금 재장전의 전체 길이(s) — 진행 비율의 분모
        PROPERTY( RuntimeState, Min = 0 )
        float32 _heat{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Units = m )
        float32 _zeroDistance{ 0.0f };
        PROPERTY( RuntimeState )
        hashed_string _boundWeaponID{}; ///< `_def._id` 와 같다(`replaceDefinition` 이 맞춘다)
        PROPERTY( RuntimeState )
        hashed_string _boundProjectileID{}; ///< `_shot._id` 와 같다(`replaceDefinition` · `loadProjectile` 이 맞춘다)
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{ 1u };
        PROPERTY( RuntimeState )
        Countdown _cooldown{}; ///< 다음 발까지 남은 시간. 발사는 `restart` 로 시작해 늦음을 다음 간격에서 뺀다
        PROPERTY( RuntimeState )
        Countdown _reload{};
        // 각 형식(`Radians`)은 State 역할이 없어 라디안 float32 로 든다(트랜스폼 회전과 같은 `Units = rad`). 읽고 쓰는 곳은 `getCurrentSpread` 와 이 클래스 안이다.
        PROPERTY( RuntimeState, Min = 0, Units = rad )
        float32 _currentSpread{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _magazineAmmo{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _reserveAmmo{ 0 };
        PROPERTY( Transient )
        uint8 _bFireSound : 1; ///< 낼 소리(`queueSound` 가 비운다) — 싣지 않는다(아래도)
        PROPERTY( Transient )
        uint8 _bReloadSound : 1;
        PROPERTY( Transient )
        uint8 _bEmptySound : 1;
        PROPERTY( RuntimeState )
        uint8 _bOverheated : 1; ///< 식을 때까지 쏘지 못한다
        PROPERTY( RuntimeState )
        uint8                  _bReloadAttempted : 1; ///< 이번 재장전에서 때맞춘 장전을 이미 시도했다
        [[maybe_unused]] uint8 _reserved         : 3;
    };
} // namespace sw
