/**
 * @file LightProbeVolumeComponent.h
 * @brief 라이트 프로브 볼륨 하나입니다. 축 정렬 상자 안에 균일 격자로 프로브를 두고, 베이크 결과(`.probes`)를 읽어 간접 조명으로 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/AABB.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Lighting/BakedProbeData.h"
#include "Engine/Rendering/Graphics/Lighting/LightProbeGrid.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SceneVoxelizeInput;

    /**
     * @class LightProbeVolumeComponent
     * @brief 축 정렬 상자(모양 `_volume`, 중심은 이 컴포넌트의 월드 위치) 안의 균일 프로브 격자입니다. 유니티 Adaptive Probe Volume, 언리얼 Volumetric Lightmap 의 자리입니다.
     * @details 격자의 모양은 트랜스폼과 두 칸(`_volume`, `_spacing`)에서 나옵니다(`computeLayout`). 회전과 크기 배율은 쓰지 않습니다 — 격자는 월드 축 정렬입니다.
     *          베이크(P2)가 `.probes` 를 쓰고 `_probeDataPath` 에 그 경로를 둡니다. 읽은 격자의 모양이 지금 볼륨과 다르면(옮기거나 크기를 바꾸고 다시 베이크하지 않았다)
     *          그 데이터를 쓰지 않고 오류를 남깁니다 — 옛 위치의 빛을 새 위치에 비추지 않습니다(폴백 없음). 베이크하지 않은 볼륨(경로가 빔)은 맵 검사가 경고합니다.
     *          셰이더 소비(P3)는 레지스트리로 볼륨을 모아 라이트 그리드의 항목으로 넣습니다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Light Probe Volume", Tooltip = "Grid of baked spherical-harmonics light probes for indirect lighting", Meta = "Icon=LightPoint, IconColor=Light" )
    class SW_API LightProbeVolumeComponent : public SceneComponent
    {
    public:
        /** @brief 실시간 볼륨의 복셀 장면을 모은 때의 세대 묶음입니다. 하나라도 지금과 다르면 그 사이 바뀐 메시 칸을 다시 모은다. */
        struct RealtimeVoxelSceneVersion
        {
            uint64 _primitiveSetGeneration{ 0 };  ///< `PrimitiveRegistry::getSetGeneration`
            uint64 _meshChangeGeneration{ 0 };    ///< `PrimitiveRegistry::getMeshChangeGeneration`
            uint64 _materialValueGeneration{ 0 }; ///< `MaterialCache::getRenderValueLog` 의 세대(머티리얼 캐시가 없으면 0)

            bool operator==( const RealtimeVoxelSceneVersion& other ) const
            {
                return _primitiveSetGeneration == other._primitiveSetGeneration && _meshChangeGeneration == other._meshChangeGeneration &&
                       _materialValueGeneration == other._materialValueGeneration;
            }
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LightProbeVolumeComponent );

        /** @brief 기본 볼륨 값으로 만듭니다. */
        explicit LightProbeVolumeComponent( GameObject& owner );
        /** @brief 기본 소멸자입니다. */
        ~LightProbeVolumeComponent() override = default;

        /** @brief 볼륨 상자(반 크기)입니다. 격자는 축 정렬 상자에만 놓이므로 값 형식이 상자 하나다(`VolumeBox`). */
        const VolumeBox& getVolume() const { return _volume; }
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 볼륨 상자를 설정합니다(인스펙터 편집과 같은 효과 — 간격을 프로브 상한에 맞춘다). */
        void setVolume( const VolumeBox& volume );
        /** @brief 프로브 사이 목표 간격(m)입니다. 축마다 실제 간격은 상자를 고르게 나눈 값입니다(`computeLayout`). */
        float32 getSpacing() const { return _spacing; }
        /** @brief 목표 간격을 설정합니다. */
        void setSpacing( float32 spacing );
        /** @brief 베이크 결과(`.probes`) 경로입니다. 비었으면 베이크하지 않은 볼륨입니다. */
        const string& getProbeDataPath() const { return _probeDataPath.path(); }
        /**
         * @brief 베이크가 레이가 닿은 면에 두는 반사율입니다. 물리 씬은 표면의 머티리얼을 모르므로 볼륨이 한 값으로 정한다(회색 0.5 가 기본).
         */
        float32 getBounceAlbedo() const { return _bounceAlbedo; }

        /**
         * @brief 켜져 있으면 베이크 대신 GPU 가 프로브를 프레임마다 조금씩 다시 계산합니다. 베이크 데이터는 쓰지 않는다.
         * @details 장면은 정적 메시의 점유 복셀(`SceneVoxelizeInput`)이다 — 움직이는 물체와 스킨 메시, 반투명은 빛을 가리지 않는다. 직접광이 닿은 면이 한 번 튕긴 빛(반사율 = `getBounceAlbedo`)과
         *          하늘만 담는다(베이커와 같은 규칙).
         */
        bool isRealtime() const { return _bRealtime == SW_TRUE; }
        /** @brief 실시간 갱신을 켜고 끕니다(인스펙터 편집과 같은 효과). */
        void setRealtime( bool bRealtime );
        /** @brief 실시간 갱신이 장면을 옮겨 담는 복셀 한 변의 목표 길이(m)입니다. 상자가 크면 칸 수 상한(`SceneVoxelGrid::kMaxCellsPerAxis`)에 맞춰 커진다. */
        float32 getVoxelSize() const { return _voxelSize; }
        /** @brief 실시간 갱신이 프로브 하나를 한 번 갱신할 때 쏘는 광선 수입니다. */
        uint32 getRealtimeRayCount() const { return _realtimeRayCount; }
        /** @brief 모든 프로브가 한 번씩 갱신되는 데 걸리는 프레임 수입니다(프로브를 이 수만큼의 조로 나눠 프레임마다 한 조씩 갱신한다). */
        uint32 getRealtimeUpdatePeriod() const { return _realtimeUpdatePeriod; }
        /** @brief 갱신한 값이 기록에 섞이는 비율입니다(1 이면 새 값으로 바로 바뀐다). 낮을수록 잡음이 시간에 걸쳐 평균된다. */
        float32 getRealtimeBlend() const { return _realtimeBlend; }
        /**
         * @brief 실시간 볼륨이 덮는 곳의 반사 앰비언트(하늘 색)를 프로브의 하늘 보임으로 가리는 세기입니다(0 이면 가리지 않는다 — 이전 그림).
         * @details 하늘 보임은 갱신 광선 중 복셀에 닿지 않고 하늘로 나간 몫이다. 확산은 프로브 SH 가 이미 가려 그 몫만 반사에 건다(언리얼 Lumen 의 스카이 가림 · 거리장 스카이 가림 자리).
         */
        float32 getRealtimeSkyOcclusion() const { return _realtimeSkyOcclusion; }
        /** @brief 갱신 광선이 닿은 발광 메시(머티리얼 `_emissiveColor`)의 빛에 곱하는 배율입니다(0 이면 발광을 보지 않는다 — 이전 그림). */
        float32 getRealtimeEmissiveIntensity() const { return _realtimeEmissiveIntensity; }
        /**
         * @brief 실시간 갱신이 광선을 쏘는 복셀 상자입니다 — 볼륨 상자에 광선이 닿을 바깥 여유(간격 + 고정 여유)를 더한 것입니다. 이 밖의 면은 보지 않는다(광선은 하늘로 나간다).
         */
        AABB computeRealtimeVoxelBounds() const;
        /**
         * @brief 지금 상자 · 칸 크기에 맞는 복셀 격자 캐시와 그것을 만들 때의 세대 묶음을 돌려줍니다. 없거나 상자 · 칸 크기가 바뀌었으면 nullptr 입니다.
         * @details 세대가 지금과 다르면 부르는 쪽이 그 사이 드나들거나 움직이거나 발광 값이 바뀐 메시 칸만 다시 모으거나(`SceneVoxelizer::updateScene`) 다시 만들어 `setRealtimeVoxelScene` 로 넣는다.
         *          수집 경로(`GPULightBuffer::collectSceneLights`, 게임 스레드)에서만 부른다 — 캐시는 const 수집 길에서 채우므로 mutable 이다.
         */
        shared_ptr<const SceneVoxelizeInput> findRealtimeVoxelScene( RealtimeVoxelSceneVersion& outVersion ) const;
        /** @brief `findRealtimeVoxelScene` 의 캐시를 채웁니다. @p version 은 장면을 모으기 전에 읽은 세대 묶음입니다. */
        void setRealtimeVoxelScene( shared_ptr<const SceneVoxelizeInput> scene, const RealtimeVoxelSceneVersion& version ) const;

        /**
         * @brief 지금 트랜스폼과 칸으로 격자의 모양을 구합니다. 축마다 프로브 수는 floor(크기 / 간격) + 1 이고, 상자의 양 끝에 프로브가 놓입니다.
         * @details 베이크가 이 모양으로 베이크하고, 읽은 데이터가 이 모양과 같아야 씁니다.
         */
        LightProbeGridLayout computeLayout() const;
        /**
         * @brief 쓸 수 있는 베이크 데이터입니다. 베이크하지 않았거나, 읽지 못했거나, 모양이 지금 볼륨과 다르면 nullptr 입니다(그 이유는 읽을 때 로그에 남는다).
         */
        const LightProbeGrid* findProbeData() const;
        /**
         * @brief 베이크 결과를 받아 들고 경로를 적습니다(베이크 도구가 파일을 쓴 뒤 부른다). 데이터의 모양이 지금 볼륨과 다르면 받지 않고 false 입니다.
         * @param path 그 데이터를 쓴 `.probes` 에셋 경로
         */
        [[nodiscard]] bool applyProbeData( LightProbeGrid&& grid, string_view path );
        /** @brief 베이크 데이터를 바꿀 때마다 오르는 번호입니다. 컴포넌트 번호와 함께 SH9 내용을 가린다 — 같으면 프로브 버퍼 원소를 다시 펼치지 않는다(`LightProbeElementBuilder`). */
        uint32 getProbeDataRevision() const { return _probeData.getRevision(); }

        /** @brief 씬 · 프리팹에서 읽은 뒤 간격을 프로브 상한에 맞추고(`fitSpacingToProbeLimit`) 베이크 데이터를 읽습니다. */
        void onPostLoad() override;
        /** @brief 크기 · 간격이 바뀌면 간격을 프로브 상한에 맞추고, 경로가 바뀌면 베이크 데이터를 다시 읽습니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

    private:
        /**
         * @brief 격자가 `LightProbeGridLayout::kMaxProbeCount` 를 넘으면 간격을 넘지 않는 가장 작은 값으로 올리고 경고를 남깁니다.
         * @details 크기와 간격은 인스펙터에서 따로 편집하는 칸이라 편집 하나만 보고는 거절할 수 없다. 언리얼 `PostEditChangeProperty` 처럼 바뀐 뒤 고쳐 담는다.
         *          고치지 않으면 상한을 넘은 볼륨은 프로브가 0 개가 되어 베이크 · 실시간 갱신 · 셰이더가 말없이 건너뛴다.
         */
        void fitSpacingToProbeLimit();
        /** @brief `_probeDataPath` 의 데이터를 읽습니다. 경로가 비면 데이터를 비웁니다. 읽지 못하면 오류를 남기고 비웁니다. */
        void reloadProbeData();

    private:
        PROPERTY( Category = "Light Probe", DisplayName = "Box", Tooltip = "Axis-aligned probe box as half extents" )
        VolumeBox _volume;
        PROPERTY( Category = "Light Probe", DisplayName = "Spacing", Min = 0.1, Tooltip = "Target distance between neighbouring probes", Units = m )
        float32 _spacing{ 2.0f };
        PROPERTY( Category = "Light Probe", DisplayName = "Baked Probes", Tooltip = "Baked .probes asset path (written by the probe bake)" )
        AssetRef<LightProbeGrid> _probeDataPath;
        PROPERTY( Category = "Light Probe Bake", DisplayName = "Samples Per Probe", Min = 16, Max = 65536, Tooltip = "Uniform sphere rays each probe casts while baking" )
        uint32 _bakeSampleCount{ 256 };
        PROPERTY( Category = "Light Probe Bake", DisplayName = "Bounce Albedo", Min = 0.0, Max = 1.0, Tooltip = "Reflectance assumed for every surface a bake ray hits" )
        float32 _bounceAlbedo{ 0.5f };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Realtime", Tooltip = "Update the probes on the GPU every frame instead of using a bake (static opaque meshes occlude)" )
        uint8 _bRealtime : 1; ///< 비트 필드라 리플렉션이 불리언으로 읽는다(맨 uint8 은 숫자라 씬의 "true" 를 읽지 못했다)
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Voxel Size", Min = 0.1, Tooltip = "Target voxel edge of the scene occupancy grid the realtime update traces", Units = m )
        float32 _voxelSize{ 0.5f };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Rays Per Update", Min = 8, Max = 1024, Tooltip = "Rays a probe casts each time it is refreshed" )
        uint32 _realtimeRayCount{ 64 };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Update Period", Min = 1, Max = 64, Tooltip = "Frames until every probe was refreshed once (probes are split into this many groups)" )
        uint32 _realtimeUpdatePeriod{ 8 };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Blend", Min = 0.01, Max = 1.0, Tooltip = "Share of a fresh result mixed into the stored probe (1 replaces it)" )
        float32 _realtimeBlend{ 0.1f };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Sky Occlusion", Min = 0.0, Max = 1.0, Tooltip = "How strongly the probes' sky visibility darkens the specular sky ambient inside the volume (0 keeps it)" )
        float32 _realtimeSkyOcclusion{ 0.0f };
        PROPERTY( Category = "Light Probe Realtime", DisplayName = "Emissive Intensity", Min = 0.0, Tooltip = "Scale on emissive meshes (material _emissiveColor) a probe ray hits (0 ignores emission)" )
        float32 _realtimeEmissiveIntensity{ 0.0f };

        PROPERTY( NoSave )
        BakedProbeData<LightProbeGrid> _probeData; ///< 읽은 베이크 데이터와 개정 번호(`getProbeDataRevision`)
        /// @brief 실시간 갱신의 복셀 장면 캐시입니다(`findRealtimeVoxelScene`). 게임 스레드의 수집 경로만 만진다.
        mutable shared_ptr<const SceneVoxelizeInput> _pRealtimeVoxelScene;
        PROPERTY( NoSave )
        mutable RealtimeVoxelSceneVersion _realtimeVoxelVersion; ///< 캐시를 만들 때의 세대 묶음
        PROPERTY( NoSave )
        mutable AABB _realtimeVoxelBounds; ///< 캐시를 만들 때의 상자
        PROPERTY( NoSave )
        mutable float32 _realtimeVoxelCellSize; ///< 캐시를 만들 때의 목표 칸 크기
    };
} // namespace sw
