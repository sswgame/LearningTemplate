/**
 * @file PairedAnimationNetSimulationGame.cpp
 * @brief 페어드 애니메이션 복제 키트(`Game_NetPairedAnimation`)를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 월드마다 두 프로세스 확인 씬(`paired_anim_net.scene.xml` — `py -3 -m Scripts paired-animation-session run` 이 쓰는 그 씬)을 풀어 넣는다. 씬의 세션 컴포넌트가 월드의 넷 링크로
 *          역할을 받아, 서버 월드는 기사 둘의 세션을 끝날 때마다 다시 시작해(`PairedAnimationRestartTestComponent`) 상태를 보내고 클라이언트 월드는 받아 같은 세션을 복원한다.
 *          이 게임의 세션은 가진 메시지가 없다.
 *          - 읽을 값(`Editor.NetSimulationValue`): `Sessions`(이 월드의 페어드 애니메이션 시스템이 든 세션 수 — 클라이언트 월드는 서버가 보낸 것을 복원해야 0 을 넘는다).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/World/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    /** @brief 페어드 애니메이션 복제 키트의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class PairedAnimationNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName         = "Kit: paired animation";                            ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr const utf8* kScenePath    = "dev/common/maps/motion/paired_anim_net.scene.xml"; ///< 두 프로세스 확인과 같은 씬
        static constexpr float32     kViewHeight   = 1.0f;                                               ///< 마주 선 기사 둘의 가슴 높이(m)
        static constexpr float32     kViewDistance = 5.0f;
        static constexpr float32     kViewPitch    = 0.2f;

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        /** @brief 월드 하나의 세션입니다 — 메시지는 없고, 이 월드의 세션 수를 낸다. */
        class PairedAnimationNetSimulationSession final : public INetSimulationSession
        {
        public:
            explicit PairedAnimationNetSimulationSession( GameObjectManager& manager )
                : _pManager{ &manager }
            {
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key != "Sessions" )
                    return false;
                const PairedAnimationSystem* const pSystem = PairedAnimationSystem::find( *_pManager );
                outValue.setNumber( pSystem != nullptr ? pSystem->getSessionCount() : 0u );
                return true;
            }

        private:
            GameObjectManager* _pManager; ///< 이 월드의 매니저(월드가 세션보다 오래 산다)
        };

        /** @brief 기사 둘을 마주 보는 카메라입니다(씬이 자기 바닥을 가지므로 바닥은 깔지 않는다). */
        const NetSimulationPreviewFraming kPairedAnimationFraming{
            float3{ 0.0f, PairedAnimationNetSimulationGame::kViewHeight, 0.0f },
            PairedAnimationNetSimulationGame::kViewDistance, 0.0f,
            PairedAnimationNetSimulationGame::kViewPitch, 0.0f
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_pairedAnimationNetSimulationAutoRegister{ PairedAnimationNetSimulationGame::kName, &PairedAnimationNetSimulationGame::create, kPairedAnimationFraming };
    } // namespace

    unique_ptr<INetSimulationSession> PairedAnimationNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.instantiateScene( kScenePath ) == false )
            return nullptr; // 이유는 월드가 남겼다
        return make_unique<PairedAnimationNetSimulationSession>( world.getObjectManager() );
    }

    unique_ptr<INetSimulationGame> PairedAnimationNetSimulationGame::create()
    {
        return make_unique<PairedAnimationNetSimulationGame>();
    }
} // namespace sw
