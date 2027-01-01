/**
 * @file AppearancePartDef.h
 * @brief 외형 부품의 저작 정의(`AppearancePartDef` 와 구간 · 변형 · 모프 · 채널 머티리얼 · 상태 · 피해 단계)입니다. 아이템 외형(`ItemVisualDef`)이 이것을 묶는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/View/PrimitiveRenderFlags.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePlacement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/BodyChannelLayerDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BodyShapeSet;
    class FitPartDef;
    class FitTables;
    class RigAsset;
    class Skeleton;
    class SocketSet;
    class SpriteClipAsset;
    class XMLNode;

    /** @brief 부품 종류입니다. 해석기는 차원을 구분하지 않으므로 메시 부품과 스프라이트 부품이 같은 경로를 탑니다. */
    ENUM()
    enum class AppearancePartType : uint8
    {
        Skinned = 0,      ///< 캐릭터 스켈레톤을 따르는 메시(피팅과 병합을 거친다)
        SocketPrefab,     ///< 소켓에 붙이는 프리팹(견갑, 칼집, 총)
        BodyModification, ///< 몸 수정. 모프, 머티리얼 값, 숨김 영역을 바꾸며 직접 그려지는 것은 없다
        Sprite,           ///< 2D 종이 인형 조각. `sprite` 는 스프라이트 클립(`.sprite.xml`)이고, 소켓에 붙어 `layer` 순서로 그린다(유니티 2D 종이 인형의 Sprite Renderer 묶음 자리)
    };

    /** @brief 부품이 망가질 때(맞아서, 또는 피해 단계 `breakStage` 로) 일어나는 일입니다. 언제인지는 `breakStage` 가, 무엇인지는 이것이 정한다. */
    ENUM()
    enum class AppearanceBreakMode : uint8
    {
        None = 0, ///< 떨어지지 않는다
        Detach,   ///< 통째로 떨어져 물리로 구른다
        Debris,   ///< 떨어지며 조각난다(`breakStrain`). 부품 프리팹의 파괴 컴포넌트(`FractureComponent`)가 조각을 낸다
        Sever,    ///< 통째로 떨어지고, 덮은 몸 영역(`severRegion`)이 함께 잘린다(`SkeletalDismembermentComponent`)
    };

    /**
     * @brief 메시 구간 하나의 머티리얼입니다(`<Section name material>`). `_name` 은 메시의 구간 이름이다 — 임포터가 머티리얼마다 나눈 구간(`ModelImportMaterial::readSectionPBRMaterials`).
     * @details 언리얼 Material Slot(슬롯 이름으로 덮기) · 유니티 `Renderer.materials`(서브메시 번호)의 자리다. 번호가 아니라 이름으로 짚어 메시를 다시 임포트해 구간 순서가 바뀌어도 데이터가 그대로 맞다.
     */
    REFLECT()
    struct SW_GAME_API AppearanceSectionDef
    {
        REFLECT_BODY();

        /** @brief 메시 구간 이름입니다. 비우면 메시 전체다 — 머티리얼이 하나라 임포터가 구간을 나누지 않은 메시에 별칭(`alias`)을 달 때 쓴다. 그때 부품의 구간은 이것 하나다. */
        PROPERTY()
        hashed_string _name{};
        /** @brief 구간 머티리얼입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). 해석한 부품(`ResolvedPart::_listSection`)도 이 형식이라 변형 · 규칙이 바꾼 머티리얼이 여기 든다. */
        PROPERTY( Required )
        AssetRef<Material> _material;
        /** @brief 합친 메시의 LOD 에서 이 구간을 늦게(> 1) 또는 빨리(< 1) 줄입니다(`CharacterLODSectionRule::_detail`). 적지 않으면 부품의 값입니다. */
        PROPERTY( Min = 0.05 )
        float32 _lodDetail{ 1.0f };
        /** @brief 이 LOD 단계(1 부터)부터 이 구간을 그리지 않습니다(`CharacterLODSectionRule::_dropLevel`). 0 이면 부품의 값입니다. */
        PROPERTY()
        uint32 _lodDropLevel{ 0 };
        /**
         * @brief 구간의 안정된 별칭입니다(`cloth_main`, `trim`, `buckle`, `lining`). 꾸미기 드라이브의 `include` · `exclude` 가 이 이름(또는 묶음 · 구간 이름)으로 구간을 고른다.
         * @details 임포트가 붙인 날 이름(`_name`)은 원본 파일마다 다르다 — 염색 · 화장 · 머티리얼 덮어쓰기는 별칭으로 짚어 같은 스키마를 여러 메시에 쓴다.
         */
        PROPERTY()
        hashed_string _alias{};
        PROPERTY( Name = "groups" )
        vector<hashed_string> _listGroup{}; ///< 별칭 묶음(`groups="cloth,metal"`)
        /** @brief 염색(`DyeChannel` 드라이브)이 이 구간을 건너뛰는지입니다(`dyeable="false"` — 버클 · 금속 장식). */
        PROPERTY( Name = "dyeable" )
        bool _bDyeable{ true };

        /** @brief 이름 @p tag 가 이 구간의 날 이름 · 별칭 · 묶음 중 하나면 true 입니다. */
        bool matchesTag( const hashed_string& tag ) const;
    };

    /** @brief 머티리얼 값 하나입니다. 스칼라이면 x 만 씁니다. */
    REFLECT()
    struct SW_GAME_API AppearanceMaterialValueDef
    {
        REFLECT_BODY();

        float4 _value{}; ///< 읽기가 `value` 글의 성분에서 채운다(`makeValue`). 데이터 칸이 아니다
        PROPERTY()
        hashed_string _part{}; ///< 피해 단계의 대상 부품(비어 있으면 아이템의 모든 부품)
        PROPERTY()
        hashed_string _section{}; ///< 대상 메시 구간 이름(비어 있으면 부품의 모든 구간). 구간마다 셰이더 효과를 달리할 때 쓴다
        PROPERTY( Required )
        hashed_string _name{};

        /**
         * @brief 성분 1~4 개(`value="x [y [z [w]]]"`)를 값으로 묶습니다. 모자란 성분은 0 이고, 개수가 다르면 비었습니다.
         * @details 매개변수가 스칼라인지 색인지는 읽을 때 모른다. 규칙의 `<MaterialValue>` 도 이것으로 묶는다.
         */
        [[nodiscard]] static optional<float4> makeValue( const vector<float32>& listComponent );
    };

    /**
     * @brief 몸 채널이 부품 머티리얼 스칼라를 움직이는 대응 하나입니다(`<ChannelMaterial channel name channelMin channelMax valueMin valueMax/>`).
     * @details 머리카락 길이(`Hair.Length` → `_length`)처럼 뼈가 아니라 셰이더가 받는 몸 채널을 부품이 읽는다 — 장비 층(두건이 머리를 누른다) · 프리셋 · 슬라이더가
     *          모은 같은 채널 값이 그대로 닿는다(언리얼의 커브 → 머티리얼 매개변수 자리). 채널 값을 [channelMin, channelMax] 에서 잘라 [valueMin, valueMax] 로 옮긴다.
     *          모은 값에 없는 채널은 중립 0 이다(`BodyChannelLayerDef.h`).
     */
    REFLECT()
    struct SW_GAME_API AppearanceChannelMaterialDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _channel{};
        PROPERTY( Required )
        hashed_string _name{}; ///< 머티리얼 스칼라 매개변수 이름
        PROPERTY( Required )
        float32 _channelMin{ -1.0f };
        PROPERTY( Required )
        float32 _channelMax{ 1.0f };
        PROPERTY( Required )
        float32 _valueMin{ 0.0f };
        PROPERTY( Required )
        float32 _valueMax{ 1.0f };

        /** @brief 채널 값 @p channelValue 를 머티리얼 값으로 옮깁니다(범위 밖은 끝에서 자른다). */
        float32 computeValue( float32 channelValue ) const;
    };

    /** @brief 이름 붙은 변형입니다. 메시(또는 스프라이트) · 머티리얼 · 스켈레톤 · 구간 머티리얼 · 머티리얼 값을 바꿉니다. 비워 둔 항목은 기본값을 씁니다. */
    REFLECT()
    struct SW_GAME_API AppearancePartVariantDef
    {
        REFLECT_BODY();

        vector<AppearanceSectionDef>       _listSection{};       ///< 이 변형을 고르면 이름이 같은 구간의 머티리얼을 바꾼다(`<Section name material>` — 부품이 적은 구간만)
        vector<AppearanceMaterialValueDef> _listMaterialValue{}; ///< 이 변형을 고르면 이 부품에 거는 머티리얼 값(`<Material name value section>`)
        PROPERTY( Required )
        hashed_string _name{};
        /** @brief 부품 종류가 고르는 에셋 칸입니다. `Skinned` 는 `mesh`, `SocketPrefab` 은 `prefab`, `Sprite` 는 `sprite` 하나만 적는다. 읽기가 그중 하나를 `_asset` 으로 고른다. 메시 · 프리팹은 GUID 참조로 쓴다(`AssetRef<T>` — 같은 이름의 다른 칸과 저장 꼴이 같아야 GUID 이전 도구가 칸 이름으로 가른다). */
        PROPERTY( Name = "mesh" )
        AssetRef<MeshAssetFormat> _meshAsset;
        PROPERTY( Name = "prefab" )
        AssetRef<PrefabAsset> _prefabAsset;
        PROPERTY( Name = "sprite" )
        AssetRef<SpriteClipAsset> _spriteAsset;
        hashed_string             _asset{}; ///< 종류가 고른 에셋(읽기가 위 칸에서 채운다 — 데이터 칸이 아니다)
        PROPERTY()
        AssetRef<Material> _material; ///< 구간이 있는 부품이면 모든 구간의 머티리얼을 바꾼다
        /** @brief 스킨드 부품(`<Variant>`)이 이 변형에서 쓰는 스켈레톤입니다 — 스켈레톤 변형(`SkeletonVariant`)을 적으면 외형이 런타임에 뼈 비율을 고릅니다(꾸미기 선택 · 규칙 · 피해 단계가 고르는 변형과 같은 길). */
        PROPERTY()
        AssetRef<Skeleton> _skeleton;

        AppearancePartVariantDef();
    };

    /** @brief 모프 가중치 하나입니다. */
    REFLECT()
    struct AppearanceMorphDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        float32 _weight{ 1.0f }; ///< `weight` 를 적지 않으면 모프를 다 건다
    };

    /** @brief 부품 하나입니다. 기반의 배치 칸은 소켓 부착과 스프라이트의 기본 배치입니다. */
    REFLECT()
    struct SW_GAME_API AppearancePartDef : public AppearancePlacement
    {
        REFLECT_BODY();

        vector<AppearancePartVariantDef> _listVariant{};         ///< 메시 변형(기본, 짧은 소매, 모자 밑 머리, 망토 구멍)
        vector<AppearancePartVariantDef> _listMaterialVariant{}; ///< 머티리얼 변형(위장, 사막)
        /**
         * @brief 스킨드 부품의 메시 구간마다 머티리얼입니다(`<Section name material>` — `_name` 은 구간 이름). 적으면 이 구간들만 그린다.
         * @details 머티리얼이 여럿인 모델(몸 · 머리카락 · 눈)을 임포터가 구간으로 나눈 메시다(`ModelImportMaterial::readSectionPBRMaterials`). 주 메시가 첫 구간을,
         *          `MeshSectionComponent` 가 나머지를 그린다(임포터의 구간 프리팹과 같은 모양). 부품의 `material` 과 함께 쓸 수 없다(어느 구간의 것인지 모른다).
         *          변형(`<Variant>` · `<MaterialVariant>` 의 `<Section>`)과 규칙(`<SwapMaterial section>`)이 구간 이름으로 머티리얼을 바꾸고, 머티리얼 값(`section`)이 구간 하나에만 걸린다.
         */
        vector<AppearanceSectionDef>         _listSection{};
        vector<AppearanceMorphDef>           _listMorph{};           ///< 몸 수정: 몸에 적용하는 모프
        vector<AppearanceMaterialValueDef>   _listMaterialValue{};   ///< 몸 수정: 몸 머티리얼 값
        vector<AppearanceChannelMaterialDef> _listChannelMaterial{}; ///< 몸 채널이 이 부품 머티리얼에 거는 스칼라(`<ChannelMaterial>` — 머리카락 길이)
        vector<hashed_string>                _listHiddenRegion{};    ///< 몸 수정: 숨길 몸 영역
        optional<PrimitiveRenderFlags>       _renderFlags{};         ///< 그리는 패스 · 렌더 레이어 · 조명 채널(`<Render castShadow="false"/>`). 적지 않으면 메시 · 프리팹이 저작한 값이다
        PROPERTY( Name = "impulse" )
        float3 _breakImpulse{}; ///< 떨어져 나갈 때의 충격 힌트(부품 로컬)
        PROPERTY( Min = 1 )
        float32 _breakStrain{ 600.0f }; ///< `breakMode="Debris"` 가 조각에 주는 변형. 기본은 부서지는 물건의 마지막 단계(`DestructibleComponent` 의 Shatter Strain)와 같다
        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        int32 _layer{ 0 }; ///< 스프라이트 부품의 레이어 안 그리기 순서(클수록 위). 스프라이트만 적는다
        /** @brief 부품 종류가 고르는 에셋 칸입니다. `Skinned` 는 `mesh`, `SocketPrefab` 은 `prefab`, `Sprite` 는 `sprite` 하나만 적는다. 읽기가 그중 하나를 `_asset` 으로 고른다. 메시 · 프리팹은 GUID 참조로 쓴다(`AssetRef<T>` — 같은 이름의 다른 칸과 저장 꼴이 같아야 GUID 이전 도구가 칸 이름으로 가른다). */
        PROPERTY( Name = "mesh" )
        AssetRef<MeshAssetFormat> _meshAsset;
        PROPERTY( Name = "prefab" )
        AssetRef<PrefabAsset> _prefabAsset;
        PROPERTY( Name = "sprite" )
        AssetRef<SpriteClipAsset> _spriteAsset;
        hashed_string             _asset{}; ///< 메시, 프리팹, 스프라이트 경로. 종류가 위 칸에서 고른다(읽기가 채우며 데이터 칸이 아니다)
        PROPERTY()
        AssetRef<Material> _material; ///< 비어 있으면 메시의 것
        PROPERTY()
        AssetRef<Skeleton> _skeleton; ///< 자기 스켈레톤. 비어 있으면 루트 본 하나짜리 암묵 스켈레톤
        PROPERTY( Name = "sockets" )
        AssetRef<SocketSet> _socketSet; ///< 부품의 소켓 에셋(`*.sockets.xml`)
        PROPERTY()
        AssetRef<RigAsset> _rig; ///< 스킨드 부품의 자기 후처리 리그(`*.rig.xml`). 있으면 몸을 리더로 따르지 않고 자기 스켈레톤을 리그가 움직인다(스프링 망토)
        PROPERTY()
        AssetRef<FitPartDef> _fit; ///< 스킨드 부품의 피팅 데이터(`*.partfit.xml` — 겹 · 프로필 · 숨김 영역). 있으면 몸과 함께 피팅해 베이크한 메시를 그린다
        PROPERTY()
        AssetRef<FitTables> _fitTables; ///< 몸 부품의 피팅 표(`*.fit.xml` — 겹 · 영역 · 프로필 · 상호작용). 몸에만 적는다
        PROPERTY()
        AssetRef<BodyShapeSet> _bodyShapes; ///< 몸 부품의 체형 축 데이터(`*.bodyshape.xml`). 꾸미기의 `BoneProportion` 대상 이름이 이 축 이름이다. 몸에만 적는다
        PROPERTY()
        hashed_string _breakStage{}; ///< 이 피해 단계에 이르면 저절로 망가진다. 비어 있으면 맞아서만 망가진다
        PROPERTY()
        hashed_string _severRegion{}; ///< 망가질 때 함께 자를 몸 영역(`breakMode="Sever"` 일 때 필수, 다른 방식은 적지 않는다)
        PROPERTY( Min = 0.05 )
        float32 _lodDetail{ 1.0f }; ///< 병합하는 스킨드 부품: 합친 메시 LOD 에서 늦게(> 1, 얼굴) 또는 빨리(< 1) 줄인다(`CharacterLODSectionRule::_detail`)
        PROPERTY()
        uint32 _lodDropLevel{ 0 }; ///< 병합하는 스킨드 부품: 이 LOD 단계(1 부터)부터 그리지 않는다(눈썹 · 장식). 0 이면 빼지 않는다
        PROPERTY( Required )
        AppearancePartType _type{ AppearancePartType::Skinned };
        PROPERTY()
        optional<bool> _bDeforms{}; ///< 적은 `deforms`. 판정은 `canDeform()` 다
        PROPERTY()
        optional<AppearanceBreakMode> _breakMode{}; ///< 적은 `breakMode`. 판정은 `getBreakMode()` 다

        /** @brief 스킨드로 휘는지입니다(적지 않으면 스킨드만 휜다). `deforms="false"` 인 스킨드는 소켓(본 이름 포함) 하나를 따르는 단단한 메시 조각이다(소켓 필수). */
        bool canDeform() const { return _bDeforms.value_or( _type == AppearancePartType::Skinned ); }
        /** @brief 망가질 때(맞아서, 또는 피해 단계로) 일어나는 일입니다. 적지 않으면 부서지는 단계를 적은 부품만 통째로 떨어진다. */
        AppearanceBreakMode getBreakMode() const { return _breakMode.value_or( _breakStage.empty() ? AppearanceBreakMode::None : AppearanceBreakMode::Detach ); }

        const AppearancePartVariantDef* findVariant( const hashed_string& name ) const;
        const AppearancePartVariantDef* findMaterialVariant( const hashed_string& name ) const;
        const AppearanceSectionDef*     findSection( const hashed_string& name ) const;

        AppearancePartDef(); // 에셋 종류가 완전한 자리(.cpp)에서 짓는다
    };

    /** @brief 상태가 부품 하나를 옮기는 배치(`<Place part socket offset rotation>`)입니다. */
    REFLECT()
    struct SW_GAME_API AppearanceStatePlacementDef : public AppearancePlacement
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _part{};
    };

    /** @brief 외형 상태 하나입니다(뽑음, 꽂음, 켬, 끔). 부품을 다른 소켓으로 옮기거나 숨깁니다. 같은 인스턴스를 옮기므로 다시 스폰하지 않습니다. */
    REFLECT()
    struct SW_GAME_API AppearanceStateDef
    {
        REFLECT_BODY();

        vector<AppearanceStatePlacementDef> _listPlacement{};
        vector<hashed_string>               _listHiddenPart{};
        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief 피해 단계가 부품 하나의 메시 변형을 고르는 짝(`<Variant part name>`)입니다. */
    REFLECT()
    struct SW_GAME_API AppearanceStageVariantDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _part{};
        PROPERTY( Required, Name = "name" )
        hashed_string _variant{};
    };

    /** @brief 피해 단계 하나입니다(멀쩡, 상함, 부서짐). 피해가 임계값 이상이면 이 단계입니다. 부품마다 메시 변형과 머티리얼 값(먼지, 녹, 찢김)을 고릅니다. */
    REFLECT()
    struct AppearanceDamageLevelDef
    {
        REFLECT_BODY();

        vector<AppearanceStageVariantDef>  _listVariant{};
        vector<AppearanceMaterialValueDef> _listMaterialValue{};
        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required, Max = 1 )
        float32 _threshold{ 0.0f };
    };
} // namespace sw
