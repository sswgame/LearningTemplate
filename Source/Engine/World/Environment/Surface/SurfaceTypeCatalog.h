/**
 * @file SurfaceTypeCatalog.h
 * @brief 표면 종류 표입니다. 바닥이 무엇인지(눈 · 모래 · 돌 · 물)와 그 표면이 하는 일(사건 반응 · 이동 계수 · 구름 저항 · 그립 · 지역 프로필)을 한 곳에 둡니다.
 * @details 표면 종류의 이름은 물리 재질 이름과 같다(`physics_settings.xml` 의 `_listMaterial`) — 콜라이더는 재질을, 지형 레이어는 그 레이어가 뜻하는 재질
 *          (`TerrainLayer::_physicsMaterial`)을, 물은 표의 `_waterType` 를 낸다(`SurfaceSample`). 언리얼 `UPhysicalMaterial::SurfaceType` · 랜드스케이프 레이어의
 *          물리 재질과 같은 자리다 — 형식(콜라이더 · 높이장 · 물)마다 데이터를 합치지 않고, 각 형식이 재질 이름 하나를 내는 어댑터가 된다.
 *          물리 마찰(`PhysicsMaterialDef::_friction`)과 게임 이동 계수(`_moveScale`)는 같은 값이라고 가정하지 않는다 — 얼음은 미끄럽지만 걷는 속도는 그대로다.
 *          지역 효과(빙판 · 용암 · 바다 · 가시덩굴)는 종류의 `_zoneProfile` 이 가리키는 지역 프로필(`*.zone.xml`, GameFramework `ZoneProfile`)이다 — 지형 레이어 · 아무 메시든
 *          콜라이더 재질이 곧 프로필을 부른다(전용 컴포넌트 없음, 언리얼 Physical Material · 유니티 PhysicMaterial 자리). 엔진은 경로만 들고 프로필을 읽지 않는다(층 방향).
 *          종류 이름이 목록의 열쇠라 게임이 덮어쓰기 층(`_listAssetLayer`)으로 종류 하나의 칸만 얹을 수 있다(Hub 가 `_zoneProfile` 을 단다).
 *          모든 물리 재질은 표에 종류가 있어야 한다(테스트 `SurfaceTypeTest.ShippedTableCoversPhysicsMaterials`) — 모르는 재질을 다른 종류로 대신하지 않는다.
 *
 *          반응 표(`_listReaction`)는 종류마다 하나다. 줄마다 사건(발걸음 · 탄 맞음 · 강체 충돌 · 끌림 · 구름 · 몸 맞음)과 조건(젖은 땅 · 부른 쪽 태그)을 적고, 소리(오디오 이벤트) ·
 *          효과(`*.vfx.xml`: 흙먼지 · 모래 · 눈 가루 · 물 튀김 · 진흙, 색 · 크기) · 발자국 도장(표면 변형 층) · 발 적시기를 낸다. 언리얼 Physical Material 의 Surface Type 에
 *          거는 반응 표 자리이고, 표면 데이터가 표면 종류 · 탄 맞음 표 · 발걸음 반응 세 곳에 흩어지지 않게 한 곳에 둔다(같은 사건은 처음 맞는 줄 하나).
 *          젖음은 줄의 조건이다 — 같은 흙이라도 땅이 젖었으면(`SurfaceSample::_wetness` ≥ `_wetThreshold`) 젖은 줄(`_bWet`)이 맞는다.
 *          웅덩이는 물(`_waterType` — 얕은 `WaterBodyComponent`)의 반응이다(밟은 표면은 발 아래 물이 정한다).
 *          땅의 젖음은 지면 머티리얼이 젖는 바로 그 값(파라미터 묶음 `_wetnessCollection` 의 `_wetnessParameter` x)이다. 보이는 젖음과 들리는 젖음이 어긋나지 않는다.
 *
 *          XML 예(`ReflectedXMLFile`):
 *          @code
 *          <SurfaceTypeCatalog _waterType="Water" _deformResolution="512" _deformExtent="16" _deformDepthRange="0.15" _wetnessCollection="engine/materials/nature/weather.matparams.xml"
 *                            _wetnessParameter="Weather" _wetThreshold="0.5" _wetFeetSteps="6" _wetPrintSize="0.12,0.26" _wetPrintDrySpeed="0.05" _stepEffectPoolSize="16">
 *            <_listType>
 *              <SurfaceTypeDef _name="Snow" _moveScale="0.85">
 *                <_listReaction>
 *                  <SurfaceReactionDef _name="step" _event="Footstep" _effect="engine/vfx/footstep/snow.vfx.xml"><_footprint _shape="Print" _size="0.14,0.28" _depth="0.06" _fillSpeed="0.0025"/></SurfaceReactionDef>
 *                </_listReaction>
 *              </SurfaceTypeDef>
 *            </_listType>
 *          </SurfaceTypeCatalog>
 *          @endcode
 *          발자국은 표면 변형 층(`SurfaceDeformSubsystem`)의 도장이다 — 눈 전용 오브젝트가 없고, 어느 종류든 반응에 `_footprint` 를 적으면 자국이 남는다.
 *          물에서 나온 발(`_feetWetness`)은 그 뒤 `_wetFeetSteps` 걸음 동안 마른 땅에 젖은 자국을 남기고(같은 층의 젖음 채널), 자국은 `_wetPrintDrySpeed` 로 마른다.
 *          변형 층의 격자 크기 · 창 너비 · 깊이 범위도 이 표가 정한다(지면 머티리얼이 읽는 텍스처 하나).
 *          물을 누른 반응(발걸음 · 탄 맞음 · 강체 충돌 줄의 `_ripple`)은 같은 층의 물결 채널에서 고리로 퍼진다 — 퍼지는 속도 · 잦아듦은 표의 `_rippleSpeed` · `_rippleDamping` 이다.
 *          소리는 오디오 이벤트 이름이라 이벤트 라이브러리를 가진 게임이 덮어쓰기 층으로 적는다 — 엔진 표는 비워 둔다(Hub: layers/shooter_3d/surface_reactions).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Environment/Surface/ZoneProfileAssetType.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class MaterialParameterCollection;
    class TagContainer;

    /** @brief 표면이 받는 사건의 종류입니다. 반응 표(`SurfaceTypeDef::_listReaction`)의 줄이 하나를 고른다. */
    ENUM()
    enum class SurfaceEvent : uint8
    {
        Footstep = 0,  ///< 발이 디딤(애니메이션 알림 `Footstep` → `SurfaceFootprintSubsystem`)
        ProjectileHit, ///< 탄이 맞음(태그 조건은 탄 태그)
        Impact,        ///< 강체가 부딪힘
        Slide,         ///< 강체가 끌림
        Roll,          ///< 강체가 구름
        BodyHit,       ///< 몸이 맞음(근접 · 탄 모두, 피해 사건 `GameObjectEvents::_hitReceived`) — 맞은 몸의 표면 종류로 고른다
    };

    /** @brief 탄이 표면에 맞았을 때의 결과입니다(`SurfaceReactionDef::_result`, `ProjectileHit` 줄만). */
    ENUM()
    enum class SurfaceProjectileResult : uint8
    {
        Default = 0, ///< 탄 데이터의 규칙 그대로(`ProjectileDef` 의 `_bounceCount` · `_pierceCount`)
        Destroy,     ///< 폭발 없이 사라진다
        Stick,       ///< 박혀 맞은 물체를 따라간다
        Bounce,      ///< 튕긴다(수면이면 물수제비)
        Pierce,      ///< 뚫고 지나간다
        Explode,     ///< 맞은 자리에서 끝나며 탄의 폭발 반경이 선다
        Sink,        ///< 유체에 잠겨 계속 간다(뜨고 가라앉는 것은 탄의 밀도가 정한다)
    };

    /** @brief 반응 줄의 조건을 견줄 접촉 한 번의 값입니다. 탄이 아닌 사건(발걸음 · 강체)은 빈 값을 낸다. */
    struct SW_API SurfaceContact
    {
        float32 _speed{ 0.0f }; ///< 맞는 순간의 속력(m/s)
        float32 _angle{ 0.0f }; ///< 진행 방향과 법선의 사이 각(도). 0 = 정면, 90 = 스침
        uint32  _seed{ 0 };     ///< 확률을 뽑는 씨앗. 같은 씨앗은 같은 결과다(리플레이 · 서버)

        /** @brief 속도 @p velocity 로 법선 @p normal 인 면에 닿은 접촉입니다. 둘 중 하나가 0 이면 정면(각 0)으로 봅니다. */
        [[nodiscard]] static SurfaceContact make( const float3& velocity, const float3& normal, uint32 seed );
    };

    /**
     * @brief 반응 표의 한 줄입니다 — 사건 하나가 이 표면에서 내는 소리 · 효과 · 발자국 도장 · 발 적시기와 탄의 결과.
     * @details 줄은 위에서 아래로 처음 맞는 하나가 이긴다(`SurfaceTypeDef::findReaction`): 사건이 같고, 젖은 줄(`_bWet`)은 땅이 젖었을 때만, 태그 조건(`_listRequiredTag`)은
     *          부른 쪽(탄)의 태그를 모두 가질 때만 맞는다. 탄 맞음 줄은 입사각 · 속도 범위와 확률(`_chance`)도 통과해야 하고, 통과하지 못하면 다음 줄을 본다.
     *          그래서 특정한 줄(젖음 · 태그 · 조건)을 일반 줄보다 위에 적는다. 줄 이름이 열쇠라 게임 덮어쓰기 층이 한 줄의 칸만 얹는다.
     *          도장 · 발 적시기는 발걸음만 읽고, 효과 색 · 크기는 효과를 그리는 쪽이 읽는다. 언리얼은 Physical Material 별 처리 코드, 여기서는 표의 칸이다.
     */
    REFLECT()
    struct SW_API SurfaceReactionDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey, Tooltip = "Row name (key for override layers)" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Event this row answers" )
        SurfaceEvent _event{ SurfaceEvent::Footstep };
        PROPERTY( Tooltip = "Only while the ground is wet (wetness at or above the table's _wetThreshold); put wet rows above dry ones" )
        bool _bWet{ false };
        PROPERTY( Tooltip = "What the projectile does (ProjectileHit rows only); Default keeps the projectile's own bounce and pierce counts" )
        SurfaceProjectileResult _result{ SurfaceProjectileResult::Default };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Effect size" )
        float32 _effectSize{ 0.1f };
        PROPERTY( Tooltip = "Tags the instigator must all have (projectile tags such as Ammo.Incendiary); empty matches any. Put tagged rows above untagged ones" )
        vector<TagID> _listRequiredTag;
        PROPERTY( Tooltip = "Audio event posted at the point (empty: silent). Event libraries belong to games, so games fill this through an override layer" )
        hashed_string _sound{};
        PROPERTY( Tooltip = "Particle effect (.vfx.xml) played once at the point: dust, sand, snow powder, splash, mud (empty: none)" )
        DataPath _effect;
        PROPERTY( ColorHDR, Tooltip = "Effect tint, HDR linear (rgb above 1 glows)" )
        float4 _effectColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Decal prefab (its primary component a Decal) stamped on the surface at the point - ProjectileHit, Impact and BodyHit rows only (empty: none)" )
        AssetRef<PrefabAsset> _decal;
        PROPERTY( Min = 0.01, Units = m, Tooltip = "Decal side" )
        float32 _decalSize{ 0.3f };
        PROPERTY( Tooltip = "Stamp the foot leaves on the surface deform layer (no depth and no rim: no footprint)" )
        SurfaceStampDef _footprint;
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How wet the feet come out (water 1, wet mud 0.4); later steps on dry ground leave wet prints" )
        float32 _feetWetness{ 0.0f };
        PROPERTY( Tooltip = "Ripple the foot, projectile or body raises on the water surface at the point - Footstep, ProjectileHit and Impact rows only (no depth: none)" )
        SurfaceRippleDef _ripple;
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Chance the row applies; a failed roll falls through to the next row (ProjectileHit rows only)" )
        float32 _chance{ 1.0f };
        PROPERTY( Min = 0.0, Max = 90.0, Tooltip = "Smallest angle from the surface normal the row applies to (ProjectileHit rows only; skipping needs a high value)" )
        Radians _minAngle{}; ///< 데이터는 도
        PROPERTY( Min = 0.0, Max = 90.0, Tooltip = "Largest angle from the surface normal the row applies to (ProjectileHit rows only)" )
        Radians _maxAngle{ Radians::fromDegrees( 90.0f ) };
        PROPERTY( Min = 0.0, Units = "m/s", Tooltip = "Smallest impact speed the row applies to (ProjectileHit rows only)" )
        float32 _minSpeed{ 0.0f };
        PROPERTY( Min = 0.0, Units = "m/s", Tooltip = "Largest impact speed the row applies to, 0 = no limit (ProjectileHit rows only)" )
        float32 _maxSpeed{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Speed and damage kept after Bounce, Pierce or Sink (Bounce also applies the projectile's _restitution)" )
        float32 _speedScale{ 1.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Pierce: how far past the hit point the projectile continues (thickness it goes through)" )
        float32 _penetrationDepth{ 0.1f };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "Stick: how long the projectile stays before it is removed, 0 = until it is recovered or pushed out by _maxStuck" )
        Duration _stickDuration{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 1, Max = 1024, Tooltip = "Stick: most projectiles stuck at once in one simulation; the oldest is removed first" )
        uint32 _maxStuck{ 32 };
        PROPERTY( Min = 0.0, Tooltip = "Sink: drag per second while under water" )
        float32 _fluidDrag{ 2.0f };

        /**
         * @brief 사건 @p event 에, 땅이 젖었는지 @p bGroundWet, 부른 쪽 태그 @p tags, 접촉 @p contact 로 이 줄이 맞는지입니다.
         * @param rowIndex 종류 안의 줄 번호. 확률을 줄마다 따로 뽑는다.
         */
        bool matches( SurfaceEvent event, bool bGroundWet, const TagContainer& tags, const SurfaceContact& contact, uint32 rowIndex ) const;
    };

    /** @brief 표면 종류 하나입니다. 이름은 물리 재질 이름과 같습니다. */
    REFLECT()
    struct SW_API SurfaceTypeDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey, Tooltip = "Surface type name; equals the physics material name that stands for it" )
        hashed_string _name{};
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Multiplier on the requested walk speed while standing on this surface (not the physics friction; resistances take the smallest)" )
        float32 _moveScale{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Rolling resistance coefficient for wheels and runners (deceleration = coefficient * gravity); ice low, sand and snow high" )
        float32 _rollingResistance{ 0.015f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Side grip scale for vehicles without a physics body (ice below 1)" )
        float32 _gripScale{ 1.0f };
        PROPERTY( Tooltip = "Reactions by event (footstep, projectile hit, impact, slide, roll); the first matching row wins" )
        vector<SurfaceReactionDef> _listReaction;
        /** @brief 지역 프로필 참조입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). `DataPath` 였을 때는 볼륨의 `AssetRef<ZoneProfile>` `_zoneProfile` 과 이름이 같아 GUID 이전 도구가 칸 꼴을 가르지 못했다. */
        PROPERTY( Tooltip = "Zone profile (*.zone.xml) applied to what stands on, touches or is submerged in this surface (empty: none)" )
        AssetRef<ZoneProfileAssetType> _zoneProfile;

        /** @brief 사건 @p event 의 처음 맞는 줄입니다(`SurfaceReactionDef::matches`). 없으면 nullptr 입니다 — 반응이 없는 사건이다. */
        const SurfaceReactionDef* findReaction( SurfaceEvent event, bool bGroundWet, const TagContainer& tags, const SurfaceContact& contact ) const;
        /** @brief 지역 프로필이 붙은 표면인지입니다. */
        bool hasZoneProfile() const { return _zoneProfile.empty() == false; }
    };

    /**
     * @class SurfaceTypeCatalog
     * @brief 표면 종류 표입니다. 엔진 기본 에셋 표의 `_surfaceTypes` 경로 하나를 공유 캐시로 읽습니다(`findDefault`).
     * @details 읽을 때 모르는 칸 · 범위 밖 값 · 빠진 필수 칸은 `ReflectedXMLFile` 이, 빈 표 · 겹친 이름 · 표에 없는 물 종류 · 틀린 발자국 도장(`SurfaceStampDef::validate`) ·
     *          크기 없는 젖은 자국은 `postLoad` 가 오류로 낸다.
     */
    REFLECT()
    struct SW_API SurfaceTypeCatalog : public ReflectedXMLAsset<SurfaceTypeCatalog>
    {
        REFLECT_BODY();
        friend struct AssetTypeLoader;

        /** @brief 이 데이터 종류입니다(등록은 `SurfaceTypeCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 공유 캐시의 종류 이름이 이 정의의 이름이다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "surfacetypes", AssetTypeDesc::PathRule{ {}, {}, ".surfacetypes.xml" }, {} );

        PROPERTY( Required, Tooltip = "Surface type a foot reports when it stands in water deeper than zero" )
        hashed_string _waterType{};
        PROPERTY( Required, Min = 16, Max = 2048, Tooltip = "Texels along each side of the surface deform layer (one texture the ground materials read)" )
        uint32 _deformResolution{ 0 };
        PROPERTY( Required, Min = 1.0, Units = m, Tooltip = "Side of the square window the surface deform layer covers ahead of the camera" )
        float32 _deformExtent{ 0.0f };
        PROPERTY( Required, Min = 0.01, Units = m, Tooltip = "Deepest sink and highest rim the deform texture can hold; deeper stamps clamp to it" )
        float32 _deformDepthRange{ 0.0f };
        PROPERTY( Min = 0, Max = 67108864, Tooltip = "GPU memory budget in bytes for the 32x32-texel tiles (16 KB each) with trenches that left the deform window; they come back when the window returns (0: drop them)" )
        uint32 _deformStoreByteCount{ 1u << 21 };
        PROPERTY( Min = 0.0, Max = 8.0, Units = "m/s", Tooltip = "Speed the ripples on water spread at (0: no ripples). The texel size limits it: a combination the layer cannot solve is a load error" )
        float32 _rippleSpeed{ 0.0f };
        PROPERTY( Min = 0.0, Max = 16.0, Tooltip = "How fast ripples die down, per second: a ring loses 63 % of its height every 2 / value seconds" )
        float32 _rippleDamping{ 0.0f };
        PROPERTY( Required, Tooltip = "Material parameter collection whose value says how wet the open ground is (the one ground materials bind for rain)" )
        DataPath _wetnessCollection;
        PROPERTY( Required, Tooltip = "Parameter of _wetnessCollection whose x is the ground wetness (0..1)" )
        hashed_string _wetnessParameter{};
        PROPERTY( Required, Min = 0.0, Max = 1.0, Tooltip = "Ground wetness from which footsteps take a type's wet response" )
        float32 _wetThreshold{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 64, Tooltip = "Steps a character leaves wet prints for after its feet got wet (water, wet mud)" )
        uint32 _wetFeetSteps{ 0 };
        PROPERTY( Required, Units = m, Tooltip = "Width and length of a wet print" )
        float2 _wetPrintSize{ 0.0f, 0.0f };
        PROPERTY( Required, Min = 0.001, Tooltip = "How fast a wet print dries (wetness per second)" )
        float32 _wetPrintDrySpeed{ 0.0f };
        PROPERTY( Required, Min = 1, Max = 256, Tooltip = "Copies of one footstep effect a scene plays at once (VFXEffectPoolSubsystem); when all play, the oldest restarts at the new step" )
        uint32 _stepEffectPoolSize{ 0 };
        PROPERTY( Tooltip = "Surface types; one per physics material" )
        vector<SurfaceTypeDef> _listType;

        /** @brief 읽은 뒤 단계입니다(`ReflectedXMLFile::finishAsset`). 이름 색인을 짓고 칸 사이 규칙을 봅니다. 어긋나면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool postLoad( string_view path );
        /**
         * @brief 젖음 파라미터 묶음 · 지역 프로필과, 반응 줄이 처음 날 때 읽힐 효과 · 데칼 프리팹의 경로를 @p inoutListPath 끝에 덧붙입니다(`AssetLoadOperation::collectReferencedAssetPaths` — 씬 미리 읽기가 표와 함께 읽는다).
         * @details 없으면 첫 발걸음 · 첫 충돌의 프레임이 동기로 읽는다. 전용 서버는 반응을 내지 않아 묶음 · 프로필만 적는다.
         */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;
        /** @brief 이름의 종류입니다. 없으면 nullptr 입니다. */
        const SurfaceTypeDef* findType( const hashed_string& name ) const;
        /** @brief 물 종류입니다(읽기가 표에 있는지 검사했다). */
        const SurfaceTypeDef& getWaterType() const;
        /**
         * @brief 열린 땅의 지금 젖음(0..1)입니다 — 파라미터 묶음 `_wetnessCollection` 의 `_wetnessParameter` x(지면 머티리얼이 젖는 값과 같다).
         * @details 묶음은 처음 부를 때 한 번 받아 쥔다(게임 스레드 — 발걸음 · 디딘 표면 질의). 받지 못하면 받기가 오류를 남기고 0 이다(다시 받지 않는다).
         */
        float32 readGroundWetness() const;

        /**
         * @brief 엔진 기본 에셋 표(`EngineDefaultAssets::_surfaceTypes`)의 표를 쥔 참조입니다. 기본 에셋 표가 없거나 읽지 못하면 오류를 남기고 빈 참조입니다.
         * @details 공유 캐시는 쥔 쪽이 없으면 표를 놓으므로(약한 표) 표를 읽는 동안 이 참조를 쥔다. 프레임마다 읽는 쪽은 한 번 받아 멤버로 쥐고 `get()` 으로 읽는다(받을 때마다
         *          경로 조회 · 잠금이 든다). `SharedAssetRef` 라 파일을 고쳐 다시 읽히면 쥔 참조가 새 판을 따라간다. `SurfaceSample::_pType` 는 이 참조가 쥔 표 안을 가리킨다.
         */
        [[nodiscard]] static SharedAssetRef<SurfaceTypeCatalog> findDefault();

    private:
        /** @brief 에셋 파일에서 읽습니다. 종류의 로더(공유 캐시)만 부른다. */
        using ReflectedXMLAsset<SurfaceTypeCatalog>::loadFromAsset;

        unordered_map<hashed_string, uint32>            _mapTypeIndex{};       ///< 종류 이름 → `_listType` 칸(`postLoad` 가 짓는다). 접촉마다 묻는 `findType` 가 해시 한 번이다
        mutable shared_ptr<MaterialParameterCollection> _pWetnessCollection{}; ///< `readGroundWetness` 가 처음 받은 묶음(게임 스레드만 만진다)
        mutable bool                                    _bWetnessRequested{ false };
    };

    /** @brief 표면 종류 표를 경로마다 한 벌 나눠 줍니다("surfacetypes", 인스턴스화는 `SurfaceTypeCatalog.cpp`). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, SurfaceTypeCatalog );
} // namespace sw
