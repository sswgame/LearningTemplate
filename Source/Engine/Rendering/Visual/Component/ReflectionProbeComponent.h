/**
 * @file ReflectionProbeComponent.h
 * @brief 반사 프로브 하나입니다. 이 위치에서 찍어 거른 둘레의 빛(`.reflprobe`)을 축 정렬 상자 안의 표면 반사로 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Lighting/BakedProbeData.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ReflectionProbeFaceSet;

    /**
     * @class ReflectionProbeComponent
     * @brief 축 정렬 상자(모양 `_volume`, 중심은 이 컴포넌트의 월드 위치) 안의 표면이 반사로 받는 빛입니다. 언리얼 Box Reflection Capture, 유니티 Reflection Probe 의 자리입니다.
     * @details 베이크(`ReflectionProbeCapture::captureProbes`, 에디터 `lighting.bakeReflectionProbes`)가 이 위치에서 면 여섯을 GPU 로 찍어 접고 거른 `.reflprobe` 를 쓰고 `_probeDataPath` 에 적는다.
     *          읽은 데이터의 찍은 위치가 지금 위치와 다르면(옮기고 다시 베이크하지 않았다) 쓰지 않고 오류를 남긴다 — 옛 자리의 반사를 새 자리에 비추지 않는다(폴백 없음).
     *          `_bRealtime` 이면 도는 동안 렌더러가 같은 자리에서 면을 프레임마다 하나씩 다시 찍어 데이터를 갈아 끼운다(`RealtimeReflectionCapture`, 언리얼 Real Time Capture · 유니티 Realtime 모드의
     *          Time Slicing). 옮겨 다니는 프로브는 한 바퀴 늦은 자리의 반사를 그 찍은 자리로 시차 보정해 쓰므로 위치를 견주지 않는다.
     *          셰이더 소비는 라이트 목록의 `SW_LIGHT_TYPE_REFLECTION_PROBE` 원소(그리드 항목)다(`GPULightBuffer::collectSceneLights`). 상자 밖은 받지 않고, 경계 안쪽 `_blendDistance` 동안
     *          앰비언트 반사로 섞여 사라진다. 상자에 닿는 점으로 반사 방향을 고친다(시차 보정, 셰이더 `LightData::sampleReflectionProbe`) — 상자가 방과 맞을수록 가까운 벽의 반사가 맞다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Reflection Probe", Tooltip = "Baked reflection of the surroundings for surfaces inside a box", Meta = "Icon=LightPoint, IconColor=Light" )
    class SW_API ReflectionProbeComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ReflectionProbeComponent );

        /** @brief 기본 프로브 값으로 만듭니다. */
        explicit ReflectionProbeComponent( GameObject& owner );
        /** @brief 기본 소멸자입니다. */
        ~ReflectionProbeComponent() override = default;

        /** @brief 반사를 받는 상자(반 크기)입니다. 시차 보정이 축 정렬 상자 식이라 값 형식이 상자 하나다(`VolumeBox`). */
        const VolumeBox& getVolume() const { return _volume; }
        /** @brief 구운 데이터 @p data 를 찍은 자리를 지금 월드 원점 기준으로 옮긴 것입니다(에셋에는 절대 자리로 적혀 있다). */
        float3 computeLocalCapturePosition( const ReflectionProbeAsset& data ) const;
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 상자 경계 안쪽에서 반사가 앰비언트로 섞여 사라지는 폭(m)입니다. */
        float32 getBlendDistance() const { return _blendDistance; }
        /** @brief 베이크 결과(`.reflprobe`) 경로입니다. 비었으면 베이크하지 않은 프로브입니다. */
        const string& getProbeDataPath() const { return _probeDataPath.path(); }

        /** @brief 쓸 수 있는 반사 데이터입니다. 베이크하지 않았거나, 읽지 못했거나, 구운 위치가 지금 위치와 다르면 nullptr 입니다. 실시간으로 찍은 데이터는 위치를 견주지 않는다. */
        const ReflectionProbeAsset* findProbeData() const;
        /**
         * @brief 베이크 결과를 받아 들고 경로를 적습니다(베이크 도구가 파일을 쓴 뒤 부른다). 데이터가 깨졌거나 찍은 위치가 지금 위치와 다르면 받지 않고 false 입니다.
         * @param path 그 데이터를 쓴 `.reflprobe` 에셋 경로
         */
        [[nodiscard]] bool applyProbeData( ReflectionProbeAsset&& data, string_view path );
        /** @brief 도는 동안 둘레를 다시 찍는지(실시간 반사)입니다. */
        bool isRealtime() const { return _bRealtime == SW_TRUE; }
        /** @brief 실시간 반사를 켜고 끕니다(인스펙터 편집과 같은 효과). 끄면 구운 데이터로 돌아간다. */
        void setRealtime( bool bRealtime );
        /** @brief 지금 위치와 이 프로브의 면 · 거르기 칸으로 찍을 면 여섯을 만듭니다(픽셀은 빈 채). 베이크와 실시간 갱신이 함께 쓴다. */
        ReflectionProbeFaceSet makeFaceSet( uint32 mipCount ) const;
        /**
         * @brief 실시간으로 찍어 거른 결과를 받아 듭니다. 깨진 데이터면 받지 않고 false 입니다.
         * @details 찍는 사이 프로브가 움직였어도 받는다 - 데이터가 찍은 자리를 들고 있어 시차 보정이 그 자리로 셈한다.
         */
        [[nodiscard]] bool applyRealtimeProbeData( ReflectionProbeAsset&& data );
        /** @brief 베이크 데이터를 바꿀 때마다 오르는 번호입니다. 컴포넌트 번호와 함께 텍셀 내용을 가린다 — 같으면 프로브 버퍼 원소를 다시 펼치지 않는다(`LightProbeElementBuilder`). */
        uint32 getProbeDataRevision() const { return _probeData.getRevision(); }

        /** @brief 씬 · 프리팹에서 읽은 뒤 베이크 데이터를 읽습니다. */
        void onPostLoad() override;
        /** @brief 경로가 바뀌면 베이크 데이터를 다시 읽습니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

    private:
        /** @brief `_probeDataPath` 의 데이터를 읽습니다. 경로가 비면 데이터를 비웁니다. 읽지 못하면 오류를 남기고 비웁니다. */
        void reloadProbeData();
        /** @brief 데이터의 찍은 위치가 지금 위치와 같은지 봅니다. */
        bool matchesCapturePosition( const ReflectionProbeAsset& data ) const;

    private:
        PROPERTY( Category = "Reflection Probe", DisplayName = "Box", Tooltip = "Axis-aligned box that receives this reflection, as half extents" )
        VolumeBox _volume;
        PROPERTY( Category = "Reflection Probe", DisplayName = "Blend Distance", Min = 0.0, Tooltip = "Width inside the box border where the reflection fades to the ambient one", Units = m )
        float32 _blendDistance{ 1.0f };
        PROPERTY( Category = "Reflection Probe", DisplayName = "Baked Reflection", Tooltip = "Baked .reflprobe asset path (written by the reflection bake)" )
        AssetRef<ReflectionProbeAsset> _probeDataPath;
        PROPERTY( Category = "Reflection Probe Bake", DisplayName = "Resolution", Min = 4, Max = 256, Tooltip = "Octahedral texels per side of each roughness level" )
        uint32 _resolution{ 32 };
        PROPERTY( Category = "Reflection Probe Bake", DisplayName = "Capture Resolution", Min = 16, Max = 1024, Tooltip = "Pixels per side of each of the six captured faces" )
        uint32 _captureResolution{ 128 };
        PROPERTY( Category = "Reflection Probe Bake", DisplayName = "Samples Per Texel", Min = 1, Max = 4096, Tooltip = "GGX samples each prefiltered texel takes" )
        uint32 _bakeSampleCount{ 128 };
        PROPERTY( Transient )
        BakedProbeData<ReflectionProbeAsset> _probeData; ///< 지금 쓰는 데이터(구웠거나 실시간으로 찍었다)와 개정 번호(`getProbeDataRevision`)
        PROPERTY( Category = "Reflection Probe Realtime", DisplayName = "Realtime", Tooltip = "Capture the surroundings again while the game runs, one face at a time, instead of using only the bake" )
        uint8 _bRealtime : 1; ///< 기본은 끈다 - 켠 프로브가 있는 동안 추가 뷰 하나를 더 그린다
        PROPERTY( Transient )
        uint8 _bRealtimeData : 1; ///< `_probeData` 가 실시간으로 찍은 것이다
    };
} // namespace sw
