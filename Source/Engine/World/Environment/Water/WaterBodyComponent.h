/**
 * @file WaterBodyComponent.h
 * @brief 물입니다. 호수(사각 수면)와 강(경로를 따르는 띠)에 거스트너 파도, 깊이 색, 프레넬, 물가 거품을 입히고, 수면 높이, 노멀, 흐름, 물속 질의를 제공합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Material/CachedMaterialInstance.h"
#include "Engine/World/Environment/Water/WaterWaveMath.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Material;
    class Mesh;
    struct MeshAssetData;
    struct MeshAssetFormat;
    struct FogSettings;

    class FixedStepContext;
    class GameObjectManager;
    class MeshInstanceBatch;
    class PrimitiveRegistry;
    class TerrainHeightfield;
    class WaterBodyComponent;

    /** @brief 수면의 형태입니다. */
    ENUM()
    enum class WaterBodyShape : uint8
    {
        Lake = 0, ///< 오너 위치를 중심으로 한 사각 수면이다(`_size`).
        River,    ///< `_listRiverPoint` 를 이은 띠다(폭 `_riverWidth`). 점마다 수면 높이가 다르다.
        Ocean,    ///< 끝없는 바다다. 어디든 덮고(호수 · 강이 겹치면 그쪽이 이긴다), 그리는 LOD 격자가 시점을 따라간다. `_size` 는 그리는 폭이다.
    };

    /**
     * @brief 흐름을 가르는 장애물 하나입니다(기둥 · 바위 · 벽 · 둑). 두 점을 이은 선분을 반지름만큼 두껍게 한 모양이고, 두 점이 같으면 원기둥입니다.
     * @details 막는 충돌은 따로 둔 강체가 맡는다 — 이 값은 물살만 바꾼다. 강 점과 같은 오너 기준 좌표(x, z)다.
     */
    REFLECT()
    struct SW_API WaterFlowObstacle
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "One end of the obstacle's center line (x, z), relative to the owner", Units = m, Meta = "Shape=Point, ShapeAxes=Ground" )
        float2 _start{};
        PROPERTY( Tooltip = "Other end (x, z); same as the start for a round pillar", Units = m, Meta = "Shape=Point, ShapeAxes=Ground" )
        float2 _end{};
        PROPERTY( Min = 0.01, Tooltip = "Half thickness around the center line", Units = m, Meta = "Shape=None" )
        float32 _radius{ 0.5f };
    };

    /**
     * @class IWaterSurfacePreview
     * @brief 구운 수면이 없는 물의 수면 메시를 짓는 쪽입니다(소스 실행 · 에디터 미리보기). 워커에서도 부릅니다(그때 물과 지형은 사본이다). 구현은 상태를 두지 않습니다.
     * @details 메시 짓기는 도구의 일이라 개발 전용 폴더(`Dev/Tools/World/WaterSurfaceBuilder`)가 정적 등록으로 하나 건다. 배포는 그 폴더를 짓지 않아 창구가 없고,
     *          쿠킹이 구운 수면(`_bakedSurface`)만 읽는다(`ISplineRoadPreview` 와 같은 갈림).
     */
    class SW_API IWaterSurfacePreview
    {
    public:
        virtual ~IWaterSurfacePreview() = default;

        /** @brief @p water 의 수면 기하를 오너 원점 @p origin 기준 로컬로 @p outData 에 짓습니다(깊이는 @p pTerrain 에서, 없으면 깊은 물). 지을 것이 없으면 false 입니다. */
        [[nodiscard]] virtual bool buildSurface( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData ) const = 0;

        /** @brief 개발 전용 소스가 정적 객체로 창구를 겁니다(이미지에 하나). */
        using AutoRegister = SubscribeAutoRegister<IWaterSurfacePreview, IWaterSurfacePreview*>;

    private:
        friend AutoRegister;

        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( IWaterSurfacePreview* pPreview );
    };

    /**
     * @class WaterBodyComponent
     * @brief 수면 메시(격자) 하나를 `MeshInstanceBatch` 로 그리고(반투명 패스), 같은 파도 식으로 CPU 질의에 답합니다.
     * @details 파도는 월드 (x, z) 의 함수라 수면 메시를 어디에 두든 이어지고, CPU 질의(`computeSurfaceHeight`)와 정점 셰이더가 같은 값을 낸다
     *          (`WaterWaveMath` 가 셰이더와 같은 글 `gerstner_math.hlsli` 를 컴파일한다). 파도 시간은 이 컴포넌트가 틱마다 쌓아 머티리얼에 싣고,
     *          질의도 그 시간을 쓴다.
     *          수면 메시는 쿠킹이 굽는다(`_bakedSurface` 의 구간 `_bakedSection`, 씬마다 파일 하나). 구운 수면이 없으면 미리보기 창구(`IWaterSurfacePreview`, 개발 전용)가 짓고,
     *          둘 다 없으면(배포의 쿠킹하지 않은 물) 오류를 남기고 그리지 않는다. 질의(높이 · 흐름)는 메시가 아니라 저장된 모양(`_size` · `_listRiverPoint`)과 파도 식으로 답한다.
     *          수면 아래 깊이는 메시를 만들 때 지형(`TerrainComponent`)을 읽어 정점 색 알파에 베이크한다. 반투명 패스에는 장면 깊이 입력이 없어
     *          화면 공간에서 두께를 측정할 수 없기 때문이다. 지형이 없으면 깊은 물이다. 강은 정점 색 rg 에 흐름 방향(× 빠르기 배율), b 에 거친 정도를 싣는다(물결 · 거품).
     *          강 경로가 내려가면 그만큼 빨라지고 거칠어지며(`_rapidSpeedScale`), 가파른 낙수의 발치는 아래로 누르며 밀어낸다.
     *          강 경로는 점 목록이다. 같은 오브젝트에 스플라인 어댑터(GameFramework `SplineRiverPathComponent`)가 있으면 어댑터가 점을 만들어 넘기고(`setRiverPathFromSource`)
     *          점 목록은 읽기 전용이 된다 — Engine 이 GameFramework 의 스플라인을 읽을 수 없어(층 방향) 어댑터가 쪽에서 밀어 넣는다.
     *          흐름(`tryComputeFlowVelocity`)은 물 자체의 해류다 — 강은 경로를 따라(첫 점 → 끝 점, 정점 색의 흐름 방향과 같다), 호수는 `_flowDirection` 쪽으로 `_flowSpeed`.
     *          뜨는 바디(`BuoyancyComponent`)와 배(`BoatComponent`)가 물 저항을 이 흐름에 대한 상대 속도로 계산해 흐름을 탄다(언리얼 Water 강의 Velocity 칸 자리).
     *          지역 효과의 흐름 · 소용돌이 필드는 이 위에 더해진다. 파도 진폭은 런타임 배율(`setWaveAmplitudeScale` — 날씨가 폭풍에 키운다)을 곱해 화면과 질의에 함께 싣는다.
     *          `BuoyancyComponent` 를 붙이지 않은 동적 강체도 물에 닿으면 셰이프 부피와 질량(재질 밀도)으로 뜨거나 가라앉는다 — 켜진 첫 물이 고정 스텝마다 한 번 훑는다
     *          (`applyFloatingBodies`).
     *          스레드: 질의는 읽기만 한다. 메시 다시 만들기(`rebuildSurface`)는 틱 밖에서만 호출한다. 메시는 워커가 읽거나 짓고, 다 되면 씬 프레임의 도착 단계가 배치를 갈아 끼운다.
     *          그 몇 프레임 동안 화면은 앞 수면(처음이면 없음)이고 질의는 새 모양이다. 결정적 실행은 그 자리에서 끝낸다(`FrameJob::isBackgroundAvailable`).
     */
    REFLECT( Category = "Environment", DisplayName = "Water Body", Tooltip = "Lake or river surface with Gerstner waves and surface queries", Meta = "Icon=Water, IconColor=Environment" )
    class SW_API WaterBodyComponent : public SceneComponent
    {
    public:
        /** @brief 물 한 자리의 흐름입니다(강 · 호수의 질의, 수면 메시 굽기). */
        struct FlowSample
        {
            float3  _velocity{};         ///< 흐름 속도(m/s). 비탈은 아래쪽 성분이 있다
            float32 _baseHeight{ 0.0f }; ///< 파도 없는 기준면 높이
            float32 _turbulence{ 0.0f }; ///< 급류 · 낙수 정도(0..1). 거품 · 잔물결 · 소리가 읽는다
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WaterBodyComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;
        /** @brief 바다 LOD 격자 가장 안쪽 단의 반 변 셀 수입니다(짝수). 단마다 셀 크기와 반 변이 두 배가 된다. */
        static constexpr uint32 kOceanInnerHalfCells = 32;
        /** @brief 바다 LOD 단 수의 상한입니다(반 변 = 32 × 셀 × 128). */
        static constexpr uint32 kOceanMaxLevelCount = 8;
        /** @brief 물가 원의 상한입니다(머티리얼 칸 `_shore0` ~ `_shore3`). */
        static constexpr uint32 kMaxShoreCircleCount = 4;

        explicit WaterBodyComponent( GameObject& owner );
        ~WaterBodyComponent() override;

        /** @brief 수면 원점과 그린 자리를 옮깁니다 — 다시 짓지 않고, 다음 틱 전의 질의(부력)도 옮긴 자리를 본다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPostLoad() override;
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 로드 순서상 지형이 뒤에 서서 깊이를 못 구웠으면 틱 뒤에 수면을 다시 만듭니다. */
        void onBeginPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        void onTick( TickContext& context ) override;
        /** @brief 오너가 움직였다고 표시만 합니다(여러 스레드에서 불린다). 다음 틱이 틱 뒤로 다시 만들기를 미룹니다. */
        void onWorldTransformUpdated() override;

        /**
         * @brief 월드 (x, z) 의 물 흐름 속도(m/s, 수평)를 구합니다. 덮지 않는 위치면 false 를 반환합니다.
         * @details 강은 가장 가까운 경로 구간의 방향(첫 점에서 끝 점 쪽, 꺾인 점에서는 두 구간의 평균), 호수는 `_flowDirection` 방향이다. 크기는 둘 다 `_flowSpeed` 다.
         *          수면의 잔물결 · 거품(water.hlsl)도 이 속도로 흐른다.
         */
        [[nodiscard]] bool tryComputeFlowVelocity( float32 worldX, float32 worldZ, float3& outVelocity ) const;
        /** @brief 월드 (x, z) 의 급류 · 낙수 정도(0..1)입니다. 덮지 않는 위치면 비어 있습니다. */
        [[nodiscard]] optional<float32> computeTurbulence( float32 worldX, float32 worldZ ) const;
        /**
         * @brief 강 경로 좌표(@p localX, @p localZ — 오너 위치 기준)의 흐름입니다. 띠 밖이거나 강이 아니면 false 입니다. 기준 높이도 오너 기준입니다.
         * @details 경로가 가파를수록 빠르고(45° 이상에서 `_rapidSpeedScale` 배) 거칠다. 높이가 크게 떨어지는 구간의 발치에서 폭 안은 낙수가 아래로 누르며 밀어낸다.
         *          장애물(`deflectFlow`)은 아직 더하지 않은 값이다.
         *          수면 메시 굽기(`WaterSurfaceBuilder`)도 이 값을 정점에 싣는다.
         */
        [[nodiscard]] bool tryGetRiverFlow( float32 localX, float32 localZ, FlowSample& outSample ) const;
        /** @brief 진행 벡터 @p delta 의 가파름(0..1)입니다. 45° 이상(수직 포함)이 1 입니다. */
        static float32 computeSteepness( const float3& delta );
        /** @brief 가파름 @p steepness 에서의 흐름 속력(m/s)입니다. */
        float32 computeRapidSpeed( float32 steepness ) const;
        /** @brief 가파름과 속력이 함께 정하는 거친 정도(0..1)입니다. */
        static float32 computeRapidTurbulence( float32 steepness, float32 speed );
        float32        getFlowSpeed() const { return _flowSpeed; }
        /** @brief 지금 파도 시간(초)입니다. */
        float32 getWaveTime() const { return _waveTime; }
        /** @brief 파도 시간을 정합니다(테스트와 시퀀서용). 다음 틱부터 그 값에서 쌓입니다. */
        void setWaveTime( float32 time );
        /**
         * @brief 모든 파도 진폭에 곱하는 배율입니다(1 = 적은 그대로). 날씨(GameFramework `WeatherWaveComponent`)가 폭풍에 키운다.
         * @details 저장하지 않는 런타임 값이다. 화면(머티리얼)과 질의(부력)가 같은 `getWaveVectors` 를 지나 같은 수면을 본다. 바운드는 다음 틱에 고친다.
         */
        void setWaveAmplitudeScale( float32 scale );
        FUNCTION( Watch = "Water.WaveScale", Tooltip = "Runtime multiplier on the wave amplitude of the target's water body" )
        float32 getWaveAmplitudeScale() const { return _waveAmplitudeScale; }

        /**
         * @brief @p manager 의 물 가운데 @p viewPosition 을 물속에 둔 첫 물의 안개를 @p outSettings 에 채웁니다. 물속 안개를 켠 물만 봅니다. 없으면 false 이고 @p outSettings 는 그대로입니다.
         * @details 높이 감쇠 0 의 균일 안개이고 라이트 산란 · 볼륨은 없다(나머지 칸은 `FogSettings` 기본값). `FogComponent::tryGetFog` 가 이 값으로 컴포넌트의 안개를 덮는다.
         */
        [[nodiscard]] static bool tryGetUnderwaterFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings );
        /** @brief 바다 격자가 @p halfExtent 를 덮는 데 드는 LOD 단 수입니다(1 .. `kOceanMaxLevelCount`). */
        static uint32 computeOceanLevelCount( float32 halfExtent, float32 cellSize );
        /** @brief @p manager 의 바다 격자를 시점 @p viewPosition 아래로 옮깁니다(그리기만, 질의는 그대로). 게임 스레드, 틱 밖에서 부릅니다. */
        static void followView( const GameObjectManager& manager, const float3& viewPosition );
        /** @brief @p manager 의 물 가운데 월드 (x, z) 를 덮는 첫 물입니다. 빌린 포인터입니다. */
        static WaterBodyComponent* findWaterAt( const GameObjectManager& manager, float32 worldX, float32 worldZ );
        /**
         * @brief @p point 의 (x, z) 를 덮는 물과 그 지금 수면 높이 · 흐름 속도를 구합니다. 덮는 물이 없으면 nullptr 입니다.
         * @details 겹친 물은 점 위에 있는 수면 가운데 가장 낮은 것이고, 모두 점 아래면 가장 높은 것이다. 바다는 다른 물이 없을 때만 본다.
         *          기준면 찾기(강은 모든 구간을 훑는다)를 물마다 한 번만 한다 — 부력이 폰툰마다 고정 걸음마다 부른다.
         */
        static const WaterBodyComponent* findSurfaceAt( const GameObjectManager& manager, const float3& point, float32& outHeight, float3& outFlowVelocity );
        /** @brief `findSurfaceAt` 이 고를 물이 @p worldPosition 을 물속에 두면(`isUnderwater` 와 같은 판정) 그 물과 깊이이고, 아니면 nullptr 입니다. 기준면 찾기를 한 번만 합니다. */
        static const WaterBodyComponent* findUnderwaterAt( const GameObjectManager& manager, const float3& worldPosition, float32& outDepth );

        void setShape( WaterBodyShape shape ) { _shape = shape; }
        void setSize( const float2& size ) { _size = size; }
        void setWaves( const vector<GerstnerWave>& listWave ) { _listWave = listWave; }
        /** @brief 흐름을 정하고 머티리얼에 바로 싣습니다. @p direction 은 호수만 읽습니다(라디안, +x 에서 +z 쪽으로). */
        void setFlow( float32 speed, float32 direction );
        /**
         * @brief 장애물이 없을 때의 흐름 @p velocity(x, z)를 장애물(`_listFlowObstacle`) 둘레로 돌립니다. @p localPosition 은 오너 기준 (x, z) 입니다.
         * @details 흐름 함수를 장애물 거리로 눌러 그 회전을 취한다 — 면을 뚫지 않고(면에서는 접선만 남는다) 물이 모이거나 사라지지 않는다. 저장된 모양에서 바로 셈하므로 흐름 지도를 굽지 않는다.
         * @see R. Bridson 외, Curl-Noise for Procedural Fluid Flow, SIGGRAPH 2007(식 4 의 램프)
         */
        float2 deflectFlow( const float2& localPosition, const float2& velocity ) const;
        void   setRiverPath( const vector<float3>& listPoint, float32 width );
        /**
         * @brief 지형 없이 놓인 물가(섬 · 암초)를 원으로 알립니다. 항목은 (월드 x, 월드 z, 반지름, 물가에서 1 m 멀어질 때의 깊이)이고 `kMaxShoreCircleCount` 를 넘는 항목은 오류를 남기고 버립니다.
         * @details 그리기만 바꾼다(얕은 색 · 물가 거품). 깊이는 원 밖 거리 × 기울기와 정점에 구운 지형 깊이 중 작은 값이다. 저장하지 않는 값이라 쓰는 쪽이 판을 열 때마다 넣는다.
         */
        void setShoreCircle( const vector<float4>& listCircle );
        /**
         * @brief 강 경로를 다른 곳(스플라인 어댑터, GameFramework `SplineRiverPathComponent`)이 정한 값으로 덮고 수면을 다시 만듭니다.
         * @details 경로의 정본이 그 어댑터 하나가 되도록 `_bRiverPathDriven` 을 켠다 — 직렬화된 점 목록 `_listRiverPoint` 는 인스펙터가 막고 어댑터가 읽을 때마다 덮는다.
         *          Engine 은 GameFramework 의 스플라인을 읽을 수 없어(층 방향) 어댑터가 점을 만들어 이 함수로 넘긴다. 수면 다시 만들기는 틱 밖으로 미룬다.
         * @param listLocalPoint 이 물의 오너 위치 기준 점(월드 위치 − 오너 월드 위치, 회전 없음 — `_listRiverPoint` 와 같은 좌표). y 가 수면 높이다.
         */
        void setRiverPathFromSource( const vector<float3>& listLocalPoint );
        /** @brief 어댑터가 없어졌을 때 부릅니다 — 경로를 다시 손으로 고칠 수 있게 되고(점 목록은 마지막 값 그대로) 수면은 그대로 둡니다. */
        void                  clearRiverPathSource();
        const vector<float3>& getRiverPoints() const { return _listRiverPoint; }
        float32               getRiverWidth() const { return _riverWidth; }
        void                  setMaterialPath( string_view path ) { _materialPath = path; }
        /** @brief 이 액체가 내는 표면 종류 이름입니다. 비면 표의 물 종류다(`SurfaceSample`) — 용암 호수는 같은 물 질의에 `Lava` 를 낸다. */
        const hashed_string& getSurfaceType() const { return _surfaceType; }
        void                 setSurfaceType( const hashed_string& type ) { _surfaceType = type; }
        WaterBodyShape       getShape() const { return _shape; }
        const float2&        getSize() const { return _size; }
        float32              getCellSize() const { return _cellSize; }

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 소유 오브젝트를 켜고 끄면 수면 배치를 더티로 표시합니다. 빌더가 다시 확인합니다. */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        struct SurfaceBuild; ///< 읽거나 짓는 중인 수면 메시 하나(WaterBodyComponent.cpp)

        /** @brief 구운 수면 읽기(있으면) 또는 미리보기 짓기를 넘깁니다. 둘 다 없으면 오류를 한 번 남기고 넘기지 않습니다. 지형 깊이를 구웠는지(`_bBuiltOnTerrain`)도 정한다. */
        void startSurfaceBuild();
        /** @brief 지금 모양과 그 아래 지형의 사본으로 미리보기 짓기를 워커에 넘깁니다. 작업 풀이 없으면 그 자리에서 짓습니다. */
        FUNCTION( TestCallable )
        void launchPreviewBuild();
        /** @brief 수면 원점 아래 지형의 높이장입니다. 없으면 nullptr 입니다. 빌린 포인터다. */
        const TerrainHeightfield* findTerrainUnderSurface() const;
        /** @brief 지금 모양의 수면 메시를 넘깁니다. 이미 끝났으면(캐시에 있음 · 그 자리에서 지음) 바로 걸고, 아니면 도착을 기다립니다. 아직 기다리면 true 입니다. */
        bool requestSurfaceMesh();
        /** @brief 수면 메시를 기다리는 동안 씬 프레임마다 불립니다(`PrimitiveRegistry::addAssetWaiter`). 다 됐으면 걸고, 아직 기다리면 true 입니다. */
        static bool updateSurfaceBuild( Component& component, GameSeconds deltaTime );
        /** @brief 넘긴 수면 메시를 받아(짓는 중이면 기다린다) 배치를 갈아 끼웁니다. 넘긴 뒤 모양이 바뀌었으면 다시 넘기고 true 입니다. */
        FUNCTION( TestCallable )
        bool finishSurfaceBuild();
        /** @brief 파도를 뺀 수면 바운드 반지름(오너 원점 기준)입니다. 저장된 모양에서 구한다 — 구운 수면도 같은 값이다. */
        float32 computeSurfaceRadius() const;
        /** @brief 호수의 흐름 속도(m/s)입니다. 질의와 머티리얼이 같이 쓴다. */
        float3 computeLakeFlowVelocity() const;
        /** @brief (x, z) 의 파도 없는 기준면 높이입니다. 덮지 않으면 false 입니다. */
        [[nodiscard]] bool tryGetBaseHeight( float32 worldX, float32 worldZ, float32& outBaseHeight ) const;
        /** @brief 월드 (x, z) 의 흐름입니다(`_baseHeight` 는 월드 y). 덮지 않으면 false 입니다. */
        [[nodiscard]] bool tryGetFlow( float32 worldX, float32 worldZ, FlowSample& outSample ) const;
        /** @brief (x, z) 의 기준면 위 파도 높이입니다. @p time 이 음수면 지금 파도 시간이다. */
        float32 computeWaveHeight( float32 worldX, float32 worldZ, float32 time ) const;
        /** @brief 머티리얼 인스턴스에 파도, 색, 시간을 싣습니다. */
        void writeMaterialValues();
        /** @brief 지금 진폭 배율의 파도를 더한 수면 바운드 반지름입니다(파도가 메시를 위아래와 옆으로 민다). */
        float32 computeBoundsRadius() const;
        /** @brief 켜진 첫 바다입니다. 없으면 nullptr 입니다. */
        static WaterBodyComponent* findOcean( const GameObjectManager& manager );
        /**
         * @brief 켜진 첫 물만 일한다(물이 여럿이어도 바디 하나에 한 번). 부력 컴포넌트가 없는 깨어 있는 동적 강체에 셰이프 폰툰으로 부력 · 저항을 준다.
         * @details 트리거, 바퀴 차(`WheeledVehicleComponent` 가 침수를 정한다), 구역 유체 필드 안의 바디, 물속을 끈 마스크 볼륨(배 선체) 안의 바디는 뺀다.
         */
        void applyFloatingBodies( const FixedStepContext& context );
        /**
         * @brief 틱 중이면 틱 뒤에, 아니면 바로 수면을 다시 만듭니다. 이미 줄 섰으면 더 세우지 않는다 — 로드 · 원점 · 강 경로가 같은 프레임에 저마다 세워 같은 메시를 여러 번 지었다.
         * @details const 매니저의 명령 버퍼로 걸어서 틱(강 경로 원천 `SplineRiverPathComponent::onTick`)에서 불러도 쓰기 가능한 매니저를 꺼내지 않는다.
         */
        void queueRebuild( const GameObjectManager& manager );
        /** @brief 질의의 원점과 색인을 지금 모양으로 고치고 머티리얼 값을 실은 뒤, 수면 메시(지형 깊이 포함)를 다시 넘깁니다. 등록 전이면 메시를 만들지 않습니다. */
        FUNCTION( TestCallable )
        void rebuildSurface();
        /**
         * @brief 월드 (x, z) 의 수면 높이(월드 y)를 구합니다. 이 물이 덮지 않는 위치면 false 를 반환합니다.
         * @param time 파도 시간입니다. 음수면 현재 시간(`getWaveTime`)을 씁니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryComputeSurfaceHeight( float32 worldX, float32 worldZ, float32& outHeight, float32 time = -1.0f ) const;
        /**
         * @brief 월드 점이 이 물의 수면 아래면 true 를 반환합니다(물속 판정). @p outDepth 는 수면에서 아래로 측정한 깊이입니다.
         * @details 물속(`MaskChannel::Underwater`)을 끈 마스크 볼륨 안이면 수면 아래여도 false 다(배 선체 안). 부력은 수면 높이 질의를 따로 써 영향받지 않는다.
         */
        FUNCTION( TestCallable )
        bool isUnderwater( const float3& worldPosition, float32& outDepth ) const;
        /** @brief 이 물이 덮는 위치(파도 없는 기준면 기준)면 true 를 반환합니다. */
        FUNCTION( TestCallable )
        bool containsPosition( float32 worldX, float32 worldZ ) const;
        /** @brief 파도 값 넷(방향, 파장, 진폭 × 진폭 배율, 가파름)을 반환합니다. 셰이더에 싣는 값과 같습니다. */
        FUNCTION( TestCallable )
        void getWaveVectors( float4 ( &outArrWave )[WaterWaveMath::kMaxWaveCount] ) const;
        /** @brief 시점 @p viewPosition 을 따라 바다 격자를 옮길 자리입니다 — 가장 거친 셀 크기의 배수라 옮겨도 정점이 물 위에서 미끄러지지 않는다. y 는 수면 원점 높이입니다. */
        FUNCTION( TestCallable )
        float3 computeOceanCenter( const float3& viewPosition ) const;

    private:
        PROPERTY( Required, Category = "Water", DisplayName = "Material", Tooltip = "Water surface material (water.material)" )
        AssetRef<Material> _materialPath;
        PROPERTY( Category = "Water", DisplayName = "Surface Type",
                  Tooltip = "Surface type a foot or body in this liquid reports (empty: the table's water type); a lava lake names Lava and its zone profile does the rest" )
        hashed_string _surfaceType{};
        PROPERTY( Category = "Water", DisplayName = "Size", Units = m, Tooltip = "Lake extent along x and z, centered on the owner", Meta = "Shape=Box, ShapeAxes=Ground, ShapeScale=Half" )
        float2 _size{ 64.0f, 64.0f };
        PROPERTY( Category = "Water", DisplayName = "Cell Size", Min = 0.1, Units = m, Tooltip = "Surface grid spacing (waves need vertices)" )
        float32 _cellSize{ 1.0f };
        PROPERTY( Category = "Water", DisplayName = "River Width", Min = 0.1, Units = m )
        float32 _riverWidth{ 6.0f };
        PROPERTY( Category = "Water", DisplayName = "River Points", Units = m, EditCondition = "!_bRiverPathDriven", Meta = "Shape=Points,ShapeAxes=World",
                  Tooltip = "River centerline relative to the owner; y is the surface height (a path adapter on the same object overwrites it)" )
        vector<float3> _listRiverPoint{};
        PROPERTY( Category = "Waves", DisplayName = "Waves", Tooltip = "Up to four Gerstner waves" )
        vector<GerstnerWave> _listWave{};
        PROPERTY( Category = "Flow", DisplayName = "Obstacles", Tooltip = "Pillars, rocks and walls the current goes around (the drawn ripples of a river follow too). A wall end outside the water is a bank: all water passes the other end" )
        vector<WaterFlowObstacle> _listFlowObstacle{};
        PROPERTY( Category = "Flow", DisplayName = "Flow Speed", Min = 0.0, Units = "m/s", Tooltip = "Current that floating bodies, boats and the drawn ripples drift with (rivers: along the path, first point to last)" )
        float32 _flowSpeed{ 0.0f };
        PROPERTY( Category = "Flow", DisplayName = "Rapid Speed Scale", Min = 1.0, Tooltip = "Flow speed multiplier where the river path drops at 45 degrees or more (rapids and waterfalls)" )
        float32 _rapidSpeedScale{ 3.0f };
        PROPERTY( Category = "Flow", DisplayName = "Flow Direction", Tooltip = "Lake current direction, from +x towards +z (rivers follow their path)", Meta = "Shape=Heading, ShapeAxes=World" )
        Radians _flowDirection{};
        PROPERTY( Category = "Shading", DisplayName = "Shallow Color", Tooltip = "Alpha = opacity at the shore" )
        SRGBColor _shallowColor{ 0.349f, 0.701f, 0.701f, 0.35f };
        PROPERTY( Category = "Shading", DisplayName = "Deep Color", Tooltip = "Alpha = opacity in deep water" )
        SRGBColor _deepColor{ 0.100f, 0.313f, 0.437f, 0.92f };
        PROPERTY( Category = "Shading", DisplayName = "Sky Color", Tooltip = "Reflected at grazing angles (fresnel)" )
        SRGBColor _skyColor{ 0.55f, 0.70f, 0.85f, 1.0f };
        PROPERTY( Category = "Shading", DisplayName = "Deep Depth", Min = 0.01, Units = m, Tooltip = "Depth where the deep color is reached" )
        float32 _deepDepth{ 4.0f };
        PROPERTY( Category = "Shading", DisplayName = "Foam Width", Min = 0.0, Units = m, Tooltip = "Shore foam where the water is shallower than this" )
        float32 _foamWidth{ 0.35f };
        PROPERTY( Category = "Shading", DisplayName = "Ripple Strength", Min = 0.0, Max = 1.0, Tooltip = "Small normal ripples on top of the waves" )
        float32 _rippleStrength{ 0.35f };
        PROPERTY( Category = "Underwater", DisplayName = "Fog Color" )
        SRGBColor _fogColor{ 0.05f, 0.20f, 0.25f, 1.0f };
        PROPERTY( Category = "Underwater", DisplayName = "Fog Density", Min = 0.0 )
        float32 _fogDensity{ 0.15f };
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of the surface" )
        PrimitiveRenderFlags _renderFlags;
        PROPERTY( ReadOnly, Category = "Cook", DisplayName = "Baked Surface", Tooltip = "Surface mesh the cook baked for this water (written by the cook, empty in source scenes)" )
        AssetRef<MeshAssetFormat> _bakedSurface;
        PROPERTY( ReadOnly, Category = "Cook", DisplayName = "Baked Section", Tooltip = "Section of this water in the baked surface mesh (written by the cook)" )
        hashed_string _bakedSection{};

        PROPERTY( NoSave )
        CachedMaterialInstance _material;
        PROPERTY( NoSave )
        unique_ptr<MeshInstanceBatch> _batch;
        PROPERTY( NoSave )
        unique_ptr<SurfaceBuild> _pSurfaceBuild;      ///< 읽거나 짓는 중인 수면 메시. 배치에 걸면 비운다
        PrimitiveRegistry*       _pPrimitiveRegistry; ///< 등록된 매니저의 레지스트리(구조 링크라 생포인터)
        PROPERTY( NoSave )
        float3 _surfaceOrigin; ///< 메시를 만들 때의 오너 월드 위치다.
        PROPERTY( NoSave )
        float3 _drawCenter; ///< 그리는 메시의 지금 자리(바다만 시점을 따라 옮긴다, 나머지는 `_surfaceOrigin`)
        PROPERTY( RuntimeState )
        float32 _waveTime{ 0.0f };
        PROPERTY( NoSave )
        float32 _waveAmplitudeScale; ///< 런타임 진폭 배율(저장하지 않는다 — 날씨가 정한다)
        PROPERTY( NoSave )
        float32 _boundsWaveScale; ///< 지금 바운드가 든 진폭 배율. 배율이 바뀌면 틱이 바운드를 고친다
        PROPERTY( NoSave )
        float32 _surfaceBoundsRadius; ///< 파도를 뺀 수면 바운드 반지름(메시를 넘길 때)
        PROPERTY( NoSave )
        float4 _arrShoreCircle[kMaxShoreCircleCount]; ///< 물가 원(x, z, 반지름, 기울기). 반지름 0 은 빈 칸(`setShoreCircle`)
        PROPERTY( NoSave, ReadOnly, Watch = "Water.ShoreCircleCount", Tooltip = "Shore circles the target's water body draws foam around" )
        uint32 _shoreCircleCount{ 0 };
        PROPERTY( NoSave )
        SlotHandle _spatialEntry; ///< 위치 질의 색인 항목(`findWaterAt` · `tryGetUnderwaterFog`, 등록 ~ 해제)
        PROPERTY( Category = "Water", DisplayName = "Shape" )
        WaterBodyShape _shape{ WaterBodyShape::Lake };
        PROPERTY( NoSave )
        atomic<bool> _bOriginDirty; ///< 오너가 움직여 수면 원점이 낡았다
        PROPERTY( NoSave )
        uint8 _bBuiltOnTerrain : 1; ///< 마지막 수면이 지형 깊이를 구웠다
        PROPERTY( NoSave )
        uint8 _bRebuildQueued : 1; ///< 다시 만들기가 틱 뒤로 줄 서 있다(`queueRebuild` 가 세우고 `rebuildSurface` 가 지운다)
        PROPERTY( NoSave )
        uint8 _bSurfaceStale : 1; ///< 메시를 짓는 사이 모양이 바뀌었다. 받은 다음 다시 넘긴다
        PROPERTY( Category = "Water", DisplayName = "River Path Driven", ReadOnly, Tooltip = "A path adapter (spline) on the same object decides the river points; the list above is read-only" )
        uint8 _bRiverPathDriven : 1;
        PROPERTY( Category = "Underwater", DisplayName = "Underwater Fog", Tooltip = "A camera below this surface gets underwater fog" )
        uint8 _bUnderwaterFog : 1;
        PROPERTY( NoSave )
        uint8 _bReportedBakeMissing : 1; ///< 구운 수면도 미리보기도 없다는 오류를 한 번 남겼다
    };
} // namespace sw
