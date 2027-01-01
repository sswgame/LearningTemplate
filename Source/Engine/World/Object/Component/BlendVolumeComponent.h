/**
 * @file BlendVolumeComponent.h
 * @brief 값 묶음 볼륨의 공통 몫입니다. 모양 · 블렌드 반경 · 무게 · 우선순위와, 한 자리(카메라 · 리스너)에 닿는 볼륨을 우선순위 순으로 섞는 표집기(`blendAt`)를 둡니다.
 * @details 후처리 볼륨(`PostProcessVolumeComponent`)과 리버브 존(`AudioReverbZoneComponent`)은 이 위에 "어떤 값 묶음을 싣는가" 만 더한다. 블렌드 규칙은 여기 한 곳이다.
 *          언리얼 Post Process Volume(Priority · Blend Radius · Blend Weight · Unbound)과 유니티 Volume(Global · Local, Priority, Blend Distance, Weight)이 같은 규칙이라
 *          그대로 따른다. 블렌드 반경은 두 엔진 모두 모양 밖으로 잰다. 무게는 모양 안 1, 밖으로 반경만큼 1 → 0 에 블렌드 무게를 곱한다.
 *          시점이 드나들거나 무게가 바뀌면 블렌드 시간에 걸쳐 따라간다(`BlendVolumeHistory` — 시점마다 하나).
 *          겹친 볼륨은 우선순위가 낮은 것부터 섞어 높은 것이 마지막에 덮는다(같으면 등록 순서). 값 묶음의 섞기는 형식마다 한다(후처리는 덮어쓰기 칸 `_b…` 를 리플렉션으로 돈다).
 *          모양 · 무게 식 · 덮는 상자는 볼륨 모양 값(`VolumeShape`)이 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/BlendVolumeHistory.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BlendVolumeComponent
     * @brief 값 묶음 볼륨의 바탕입니다(파일 머리말 참고). `REFLECT( Abstract )` 라 만들 수 없고, 파생이 값 묶음과 레지스트리 표시(`SW_REGISTERED_COMPONENT`)를 든다.
     */
    REFLECT( Abstract, DisplayName = "Blend Volume", Tooltip = "Common part of volumes that blend a value set by priority and distance" )
    class SW_API BlendVolumeComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 기본 소멸자입니다. */
        ~BlendVolumeComponent() override = default;

        /** @brief 셀 나누기가 묻는 덮는 월드 상자입니다(블렌드 반경 포함). 무한 볼륨은 덮는 자리가 없어 false 입니다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 모양입니다. */
        const VolumeShape& getVolume() const { return _volume; }
        /** @brief 모양 · 블렌드 반경 · 무게 · 우선순위를 정합니다. 음수 반경은 0, 무게는 0..1 로 자른다. */
        void setVolume( const VolumeShape& volume, float32 blendRadius, float32 blendWeight, float32 priority );

        /** @brief 무게가 0 에서 1 로 바뀌는 데 걸리는 시간을 정합니다. 음수는 0(바로)입니다. */
        void setBlendTime( Duration blendTime );

        /**
         * @brief @p volumes(레지스트리 창 `ComponentRegistry::getAll<T>()`) 가운데 @p position 에 닿거나 아직 물러나는 중인 볼륨마다 @p blend( const T& 볼륨, float32 무게 ) 를 우선순위가 낮은 것부터 부릅니다.
         * @details 꺼졌거나 삭제 대기인 볼륨의 목표 무게는 0 이고, 무게가 0 이 된 볼륨은 빠진다. 같은 우선순위는 등록 순서다(안정 정렬). 카메라 · 리스너마다 프레임마다 부른다.
         * @param inoutHistory 그 시점이 드는 지난 프레임의 무게
         * @param elapsedSeconds 세계 시계가 지금까지 흐른 시간(`SceneTimeClocks::getElapsedSeconds`)
         */
        template <typename TView, typename TBlend>
        static void blendAt( const TView& volumes, const float3& position, BlendVolumeHistory& inoutHistory, float64 elapsedSeconds, TBlend&& blend );

    protected:
        /** @brief 기본 값(상자 반 크기 5 m, 반지름 5 m, 블렌드 반경 1 m, 블렌드 시간 0.5 초, 무게 1, 우선순위 0)으로 만듭니다. 파생만 부릅니다. */
        explicit BlendVolumeComponent( GameObject& owner );

    private:
        /** @brief 한 자리에 닿는 볼륨 하나입니다(섞는 차례를 정하려고 모은다). */
        struct Contribution
        {
            const BlendVolumeComponent* _pVolume;
            float32                     _weight;
        };
        /// 한 자리에 겹치는 볼륨은 몇 개라 인라인 버퍼에 든다(넘치면 힙으로 간다).
        using ContributionList = small_vector<Contribution, 8>;

        /** @brief 켜져 있고 삭제 대기가 아니면 @p position 의 무게, 아니면 0 입니다. */
        float32 computeActiveWeight( const float3& position ) const;
        /** @brief 우선순위 오름차순으로 안정 정렬합니다. */
        static void sortByPriority( ContributionList& inoutList );
        /** @brief @p position 에서의 무게(0..1)입니다. 모양 안 1, 블렌드 반경 동안 1 → 0, 그 밖 0 에 블렌드 무게를 곱한다. */
        FUNCTION( TestCallable )
        float32 computeWeight( const float3& position ) const;

    private:
        PROPERTY( Category = "Volume", DisplayName = "Shape", Tooltip = "Box, sphere or unbound (everywhere) shape of the volume" )
        VolumeShape _volume{};
        PROPERTY( Category = "Volume", DisplayName = "Blend Radius", Min = 0.0, Tooltip = "Distance outside the shape over which the weight falls from 1 to 0", Units = m, Meta = "Shape=None" )
        float32 _blendRadius{ 1.0f };
        PROPERTY( Category = "Volume", DisplayName = "Blend Time", Min = 0.0, Tooltip = "Time the weight takes to go from 0 to 1 (and back) when the viewer crosses the edge or the volume is switched; 0 follows at once. Cuts and volumes that just appeared never wait", Units = s )
        Duration _blendTime{ Duration::fromMilliseconds( 500 ) }; ///< 카메라 프리셋 블렌드의 기본값과 같다 — 시점이 바뀌는 연출과 룩이 함께 도착한다
        PROPERTY( Category = "Volume", DisplayName = "Blend Weight", Min = 0.0, Max = 1.0, Tooltip = "Weight inside the shape; 0 turns the volume off" )
        float32 _blendWeight{ 1.0f };
        PROPERTY( Category = "Volume", DisplayName = "Priority", Tooltip = "Overlapping volumes blend in rising priority; the highest wins" )
        float32 _priority{ 0.0f };
    };

    template <typename TView, typename TBlend>
    void BlendVolumeComponent::blendAt( const TView& volumes, const float3& position, BlendVolumeHistory& inoutHistory, float64 elapsedSeconds, TBlend&& blend )
    {
        using TVolume = std::remove_pointer_t<decltype( *volumes.begin() )>;
        ContributionList listContribution;
        inoutHistory.beginFrame( elapsedSeconds );
        for ( const BlendVolumeComponent* pVolume : volumes )
        {
            const float32 weight = pVolume != nullptr ? inoutHistory.advance( pVolume->getHandle(), pVolume->computeActiveWeight( position ), pVolume->_blendTime ) : 0.0f;
            if ( weight > 0.0f )
                listContribution.push_back( Contribution{ pVolume, weight } );
        }
        sortByPriority( listContribution );
        for ( const Contribution& contribution : listContribution )
        {
            blend( static_cast<const TVolume&>( *contribution._pVolume ), contribution._weight );
        }
    }
} // namespace sw
