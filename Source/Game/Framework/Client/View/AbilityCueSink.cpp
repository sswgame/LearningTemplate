#include "pch.h"

#include "Core/Log/LogOnce.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/CameraShakeChannel.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"

namespace sw
{
    /**
     * @class AbilityCueSink
     * @brief 어빌리티 게임플레이 큐의 연출(프리팹 · 소리 · 카메라 흔들림)을 냅니다(`IAbilityCueSink`). 상태가 없다.
     * @details 이름 해시가 함수 서명 글이라 익명 이름공간이 아닌 `sw` 에 둔다. 전용 서버는 이 소스를 짓지 않아 창구가 없다.
     */
    class AbilityCueSink final : public IAbilityCueSink
    {
    public:
        static constexpr const utf8* kModuleProviderName = "AbilityCueSink";

        void presentCue( const GameObjectManager& manager, const AbilityPresentationDef& presentation, const float3& position ) override
        {
            // 연출 정의 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
            const shared_ptr<const AbilityPresentationDef> pCueDef = sw::make_shared<const AbilityPresentationDef>( presentation );
            manager.executeOrDeferPostTickOnScene( [pCueDef, position]( GameObjectManager& sceneManager )
            {
                const AbilityPresentationDef& cueDef = *pCueDef;
                if ( cueDef._prefab.empty() == false )
                {
                    GameObject*     pSpawned = PrefabCache::spawnInScene( sceneManager, cueDef._prefab.view(), SpawnLifetime::Derived );
                    SceneComponent* pScene   = pSpawned != nullptr ? pSpawned->getPrimarySceneComponent() : nullptr;
                    if ( pScene != nullptr )
                    {
                        pScene->setWorldPosition( position );
                    }
                    else // 같은 큐가 맞을 때마다 나므로 한 번만 남긴다(데이터 결함이라 첫 줄로 충분하다)
                    {
                        SW_LOG_WARNING_ONCE_ID( "AbilitySystemComponent.GameplayCuePrefabCould", "Gameplay cue '%#': prefab '%#' could not be spawned or has no scene component", cueDef._cueTag.getString(), cueDef._prefab.c_str() );
                        if ( pSpawned != nullptr )
                            sceneManager.destroyGameObject( pSpawned ); // 자리를 못 잡은 큐가 원점에 쌓이지 않게
                    }
                }
                // 재생 id 는 쓰지 않는다(원샷). 빈 소리 칸과 오디오 서비스가 없는 구성(헤드리스)은 GameSound 가 거른다.
                (void)GameSound::postEvent( cueDef._soundEvent, cueDef._bPositional == SW_TRUE ? optional<float3>{ position } : nullopt );
                if ( cueDef._shake > 0.0f )
                {
                    CameraShakeRequest shake;
                    shake._origin        = position;
                    shake._amplitude     = cueDef._shake;
                    shake._duration      = cueDef._shakeDuration;
                    shake._falloffRadius = cueDef._shakeRadius;
                    sceneManager.getCameraRegistry().getShakeChannel().broadcast( shake );
                }
            } );
        }
    };

    SW_MODULE_PROVIDER( Engine, AbilityCueSink, IAbilityCueSink );
} // namespace sw
