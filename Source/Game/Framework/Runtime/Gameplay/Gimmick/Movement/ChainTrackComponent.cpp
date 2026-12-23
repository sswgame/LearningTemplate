#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ChainTrackComponent
     * @brief 체인 · 무한궤도 그림입니다. 같은 오브젝트의 스플라인(로컬 곡선)을 따라 `InstancedMeshComponent` 의 링크를 `_spacing` 간격으로 놓고 `_speed` 로 흘립니다.
     * @details 흐른 거리(한 간격으로 감은 값)를 상태로 싣습니다. 링크는 모두 같아 한 간격을 넘으면 그림이 처음과 같습니다(언리얼 스플라인 메시 · 유니티 Splines Instantiate 자리).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Chain Track", Tooltip = "Flows link instances along this object's spline" )
    class ChainTrackComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ChainTrackComponent );

        /** @brief 흐른 거리(상태 칸)를 코덱 상태로도 싣는다(`StateIO::reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ChainTrackComponent( GameObject& owner );
        ~ChainTrackComponent() override = default;

        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO_OR_REVERT();

    private:
        /** @brief @p seconds 만큼 흘려 링크를 다시 놓습니다(게임 스레드). */
        void flow( float32 seconds );

    private:
        PROPERTY( Category = "Chain", DisplayName = "Speed", Units = "m/s", Tooltip = "Along the spline; negative runs backwards" )
        float32 _speed{ 1.0f };
        PROPERTY( Category = "Chain", DisplayName = "Spacing", Units = "m", Min = 0.01, Tooltip = "Distance between links" )
        float32 _spacing{ 0.5f };
        PROPERTY( Category = "Chain", DisplayName = "Link Scale" )
        float3 _linkScale{ 0.15f, 0.1f, 0.35f };

        PROPERTY( RuntimeState )
        float32 _travel{ 0.0f }; ///< 흐른 거리(m)를 링크 간격으로 감은 값
        PROPERTY( Transient )
        float32 _pendingSeconds;

        /** @brief 링크 수 상한(데이터 실수로 간격이 아주 작을 때 메모리를 지킨다). */
        static constexpr uint32 kMaxLinkCount = 4096;
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 체인이 흐른 거리를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentRegistrar<ChainTrackComponent> s_chainTrackComponentStateRegistration{ "ChainTrackComponent" };
    } // namespace

    ChainTrackComponent::ChainTrackComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
    {
    }

    void ChainTrackComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( ChainTrackComponent& chain, GameObjectManager& )
        {
            const float32 seconds = chain._pendingSeconds;
            chain._pendingSeconds = 0.0f;
            chain.flow( seconds );
        } );
    }

    void ChainTrackComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void ChainTrackComponent::flow( float32 seconds )
    {
        const SplineComponent*  pSpline = getOwner().getComponent<SplineComponent>();
        InstancedMeshComponent* pLinks  = getOwner().getComponent<InstancedMeshComponent>();
        const bool              bUsable = pSpline != nullptr && pLinks != nullptr && _spacing > 0.0f && pSpline->getLocalPath().isValid();
        if ( bUsable == false )
            return;
        const SplinePath& path   = pSpline->getLocalPath();
        const float32     length = path.getLength();
        const float32     fit    = MathUtil::floor( length / _spacing );
        if ( fit < 1.0f )
            return;
        const uint32  count = MathUtil::min( static_cast<uint32>( fit ), kMaxLinkCount );
        const float32 pitch = length / static_cast<float32>( count ); // 닫힌 궤도에서 이음매가 벌어지지 않게 길이에 맞춘다
        _travel             = MathUtil::repeat( _travel + _speed * seconds, pitch );

        vector<InstancedMeshTransform> listLink( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            const SplineSample sample = path.sampleAtDistance( _travel + pitch * static_cast<float32>( index ) );
            listLink[index]._position = sample._position;
            // shortcut: XY 평면 궤도 전제(Z 회전만), 비틀린 궤도가 생기면 접선에서 쿼터니언을 만든다.
            listLink[index]._rotation = float3{ 0.0f, 0.0f, MathUtil::atan2( sample._tangent._y, sample._tangent._x ) };
            listLink[index]._scale    = _linkScale;
        }
        pLinks->moveInstances( std::move( listLink ) ); // 링크 메시 · 머티리얼은 인스턴스 메시 컴포넌트의 데이터다
    }
} // namespace sw

#include "ChainTrackComponent.cpp.gen.inl"
