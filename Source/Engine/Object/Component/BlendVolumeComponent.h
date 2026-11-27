/**
 * @file BlendVolumeComponent.h
 * @brief 값 묶음 볼륨의 공통 몫입니다. 모양 · 블렌드 반경 · 무게 · 우선순위와, 한 자리(카메라 · 리스너)에 닿는 볼륨을 우선순위 순으로 섞는 표집기(`blendAt`)를 둡니다.
 * @details 후처리 볼륨(`PostProcessVolumeComponent`)과 리버브 존(`AudioReverbZoneComponent`)은 이 위에 "어떤 값 묶음을 싣는가" 만 더한다. 블렌드 규칙은 여기 한 곳이다.
 *          언리얼 Post Process Volume(Priority · Blend Radius · Blend Weight · Unbound)과 유니티 Volume(Global · Local, Priority, Blend Distance, Weight)이 같은 규칙이라
 *          그대로 따른다. 블렌드 반경은 두 엔진 모두 모양 밖으로 잰다. 무게는 모양 안 1, 밖으로 반경만큼 1 → 0 에 블렌드 무게를 곱한다.
 *          겹친 볼륨은 우선순위가 낮은 것부터 섞어 높은 것이 마지막에 덮는다(같으면 등록 순서). 값 묶음의 섞기는 형식마다 한다(후처리는 덮어쓰기 칸 `_b…` 를 리플렉션으로 돈다).
 *          모양은 컴포넌트 월드 위치가 가운데인 축 정렬이다(회전 · 배율은 따르지 않는다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 값 묶음 볼륨의 모양입니다. */
    ENUM()
    enum class BlendVolumeShape : uint8
    {
        Box = 0, ///< 축 정렬 상자(반 크기)
        Sphere,  ///< 구(반지름)
        Unbound, ///< 어디서나(언리얼 bUnbound · 유니티 Global — 레벨 전체의 기본 값)
    };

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

        /** @brief @p position 에서의 무게(0..1)입니다. 모양 안 1, 블렌드 반경 동안 1 → 0, 그 밖 0 에 블렌드 무게를 곱한다. */
        float32 computeWeight( const float3& position ) const;
        /** @brief 셀 나누기가 묻는 덮는 월드 상자입니다(블렌드 반경 포함). 무한 볼륨은 덮는 자리가 없어 false 입니다. */
        bool computeStreamingBounds( AABB& outBox ) const override;
        /** @brief 우선순위입니다. 큰 것이 나중에 섞여 이긴다. */
        float32 getPriority() const { return _priority; }
        /** @brief 모양 · 크기 · 블렌드 반경 · 무게 · 우선순위를 정합니다. 음수 반지름 · 반경은 0, 무게는 0..1 로 자른다. */
        void setShape( BlendVolumeShape shape, const float3& halfExtents, float32 radius, float32 blendRadius, float32 blendWeight, float32 priority );

        /**
         * @brief @p volumes(레지스트리 창 `ComponentRegistry::getAll<T>()`) 가운데 @p position 에 닿는 볼륨마다 @p blend( const T& 볼륨, float32 무게 ) 를 우선순위가 낮은 것부터 부릅니다.
         * @details 꺼졌거나 삭제 대기거나 무게가 0 인 볼륨은 빠진다. 같은 우선순위는 등록 순서다(안정 정렬). 카메라 · 리스너마다 프레임마다 부른다.
         */
        template <typename TView, typename TBlend>
        static void blendAt( const TView& volumes, const float3& position, TBlend&& blend );

    protected:
        /** @brief 기본 값(상자 반 크기 5 m, 반지름 5 m, 블렌드 반경 1 m, 무게 1, 우선순위 0)으로 만듭니다. 파생만 부릅니다. */
        BlendVolumeComponent();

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

    private:
        PROPERTY( Category = "Volume", DisplayName = "Half Extents", Tooltip = "Box half size", Units = m, EditCondition = "_shape == Box", Meta = "Shape=Box, ShapeAxes=World" )
        float3 _halfExtents;
        PROPERTY( Category = "Volume", DisplayName = "Radius", Min = 0.0, Tooltip = "Sphere radius", Units = m, EditCondition = "_shape == Sphere", Meta = "Shape=Sphere, ShapeAxes=World" )
        float32 _radius;
        PROPERTY( Category = "Volume", DisplayName = "Blend Radius", Min = 0.0, Tooltip = "Distance outside the shape over which the weight falls from 1 to 0", Units = m )
        float32 _blendRadius;
        PROPERTY( Category = "Volume", DisplayName = "Blend Weight", Min = 0.0, Max = 1.0, Tooltip = "Weight inside the shape; 0 turns the volume off" )
        float32 _blendWeight;
        PROPERTY( Category = "Volume", DisplayName = "Priority", Tooltip = "Overlapping volumes blend in rising priority; the highest wins" )
        float32 _priority;
        PROPERTY( Category = "Volume", DisplayName = "Shape", Tooltip = "Box, Sphere or Unbound (everywhere)" )
        BlendVolumeShape _shape;
    };

    template <typename TView, typename TBlend>
    void BlendVolumeComponent::blendAt( const TView& volumes, const float3& position, TBlend&& blend )
    {
        using TVolume = std::remove_pointer_t<decltype( *volumes.begin() )>;
        ContributionList listContribution;
        for ( const BlendVolumeComponent* pVolume : volumes )
        {
            const float32 weight = pVolume != nullptr ? pVolume->computeActiveWeight( position ) : 0.0f;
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
