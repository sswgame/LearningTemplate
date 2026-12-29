#include "pch.h"

#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    namespace
    {
        struct VFXEffectPoolSubsystemInternal
        {
            /** @brief 풀 오브젝트의 이름입니다(씬 목록에서 무엇인지 보이게). */
            static constexpr const utf8* kObjectName = "VFXPooledEffect";
        };
    } // namespace

    SW_SCENE_SUBSYSTEM( VFXEffectPoolSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    VFXEffectPoolSubsystem::VFXEffectPoolSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _mapPool{}
    {
    }

    void VFXEffectPoolSubsystem::onSceneCleared()
    {
        _mapPool.clear();
    }

    bool VFXEffectPoolSubsystem::play( const hashed_string& effectPath, const float3& position, uint32 poolLimit, uint16 timeClock ) const
    {
        const bool bNothingToPlay = effectPath.empty() || poolLimit == 0;
        if ( build::kWithClientCode == false || bNothingToPlay )
            return false;
        // 오브젝트를 만들 수 있는 때(틱 밖 · 틱 뒤 게임 스레드)에 돈다 — 서비스는 매니저에서 다시 찾는다(그사이 씬이 비었어도 매니저마다 하나다).
        _pManager->executeOrDeferPostTickOnScene( [effectPath, position, poolLimit, timeClock]( GameObjectManager& manager )
        { manager.getSubsystem<VFXEffectPoolSubsystem>().playNow( effectPath, position, poolLimit, timeClock ); } );
        return true;
    }

    void VFXEffectPoolSubsystem::playNow( const hashed_string& effectPath, const float3& position, uint32 poolLimit, uint16 timeClock )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 풀의 효과는 여러 호출자가 돌려 쓴다 — 처음 튼 쪽의 용도로 세지 않는다
        EffectPool&           pool    = _mapPool[effectPath];
        VFXComponent*         pEffect = allocateEffect( pool, effectPath, poolLimit );
        if ( pEffect == nullptr )
            return;
        pEffect->getOwner().setTimeClock( timeClock ); // 돌려 쓰는 칸이라 매번 다시 정한다
        pEffect->setWorldPosition( position );
        pEffect->play();
        ++pool._playCount;
    }

    uint32 VFXEffectPoolSubsystem::getPlayCount( const hashed_string& effectPath ) const
    {
        const auto found = _mapPool.find( effectPath );
        return found != _mapPool.end() ? found->second._playCount : 0;
    }

    uint32 VFXEffectPoolSubsystem::getPoolSize( const hashed_string& effectPath ) const
    {
        const auto found = _mapPool.find( effectPath );
        return found != _mapPool.end() ? static_cast<uint32>( found->second._listEffect.size() ) : 0;
    }

    VFXComponent* VFXEffectPoolSubsystem::allocateEffect( EffectPool& pool, const hashed_string& effectPath, uint32 poolLimit )
    {
        for ( const TComponentHandle<VFXComponent>& handle : pool._listEffect )
        {
            VFXComponent* pEffect = _pManager->resolveComponent( handle );
            if ( pEffect != nullptr && pEffect->isPlaying() == false )
                return pEffect;
        }
        if ( pool._listEffect.size() < poolLimit )
        {
            VFXComponent* pEffect = createEffect( effectPath );
            if ( pEffect != nullptr )
                pool._listEffect.push_back( TComponentHandle<VFXComponent>{ pEffect } );
            return pEffect;
        }
        // 모두 재생 중이고 상한이다 — 가장 오래 전에 튼 칸을 새 자리에서 다시 튼다.
        const uint32  slot    = pool._nextSlot % static_cast<uint32>( pool._listEffect.size() );
        VFXComponent* pEffect = _pManager->resolveComponent( pool._listEffect[slot] );
        pool._nextSlot        = slot + 1;
        if ( pEffect == nullptr )
        {
            pEffect                = createEffect( effectPath ); // 누가 지운 칸 — 그 자리에 다시 만든다
            pool._listEffect[slot] = TComponentHandle<VFXComponent>{ pEffect };
        }
        return pEffect;
    }

    VFXComponent* VFXEffectPoolSubsystem::createEffect( const hashed_string& effectPath )
    {
        GameObject* pObject = _pManager->createGameObject( hashed_string( VFXEffectPoolSubsystemInternal::kObjectName ) );
        if ( pObject == nullptr )
            return nullptr;
        pObject->setTransient( true ); // 효과를 튼 쪽이 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
        VFXComponent* pEffect = pObject->addComponent<VFXComponent>();
        if ( pEffect != nullptr )
            pEffect->setEffectPath( effectPath.view() ); // 효과 정의는 공유 캐시의 한 벌이라 풀이 커져도 파일은 한 번 읽는다
        return pEffect;
    }
} // namespace sw
