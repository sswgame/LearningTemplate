/**
 * @file PairedAnimationTestFixture.h
 * @brief 페어드 애니메이션 세션 테스트 틀입니다 — 케이스 도메인에 1 초 클립 둘을 쓰고, 애니메이터 둘(Attacker 앵커 · Victim)과 정의 하나로 세션을 시작합니다.
 * @details 역할 클립은 셋의 이름이다 — 케이스 도메인의 셋 `paired/paired.animset.xml` 이 이름을 클립 파일로 잇고, 애니메이터마다 그 셋을 건다(`useAnimationSet`).
 *          세션 갱신은 `update( manager, 0 )` 으로 시계를 멈춰 둔다 — 애니메이션 단계 없이 앵커 시각과 예측이 같아 시각 검사가 지나간다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSession.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

namespace sw::test
{
    /**
     * @class PairedAnimationTestFixture
     * @brief 두 역할(둘 다 필수, 정렬 없음)의 세션을 시작해 둔 픽스처입니다.
     */
    class PairedAnimationTestFixture
    {
    public:
        PairedAnimationTestFixture()
            : _domain{}
            , _manager{}
            , _pAttacker{ nullptr }
            , _pVictim{ nullptr }
            , _session{}
        {
            shared_ptr<const PairedAnimationDef> def = writeAssets( _domain );
            _pAttacker                               = _manager.createGameObject( hashed_string( "Attacker" ) )->addComponent<SkeletalAnimatorComponent>();
            _pVictim                                 = _manager.createGameObject( hashed_string( "Victim" ) )->addComponent<SkeletalAnimatorComponent>();
            SW_REQUIRE_TRUE( _pAttacker != nullptr && _pVictim != nullptr );
            useAnimationSet( *_pAttacker );
            useAnimationSet( *_pVictim );
            _manager.mergePendingAdds();
            _session = make_unique<PairedAnimationSession>( 1u, std::move( def ) );
            const vector<PairedAnimationBinding> listBinding{
                PairedAnimationBinding{hashed_string( "Attacker" ), TComponentHandle<SkeletalAnimatorComponent>{ _pAttacker }},
                PairedAnimationBinding{  hashed_string( "Victim" ),   TComponentHandle<SkeletalAnimatorComponent>{ _pVictim }}
            };
            SW_REQUIRE_TRUE( _session->start( _manager, listBinding ) == PairedAnimationStartResult::Started );
        }
        PairedAnimationTestFixture( const PairedAnimationTestFixture& )            = delete;
        PairedAnimationTestFixture& operator=( const PairedAnimationTestFixture& ) = delete;

        GameObjectManager&         getManager() { return _manager; }
        PairedAnimationSession&    getSession() { return *_session; }
        SkeletalAnimatorComponent& getAttacker() { return *_pAttacker; }
        SkeletalAnimatorComponent& getVictim() { return *_pVictim; }
        /** @brief 시계를 멈춘 채 세션을 한 번 갱신합니다. */
        void update() { _session->update( _manager, 0.0f ); }

        /** @brief 두 역할(Attacker 앵커 · Victim, 정렬 없음)의 1 초 정의 글입니다. 에셋 경로로 세션을 여는 테스트(상호작용)는 이 글을 파일로 쓴다. */
        static constexpr const utf8* kDefXML = R"(<PairedAnimation duration="1">
                <Role name="Attacker" anchor="true" required="true" clip="attacker" enterBlend="0" exitState="idle" exitBlend="0"/>
                <Role name="Victim" required="true" clip="victim" align="None" enterBlend="0" exitState="idle" exitBlend="0"/>
            </PairedAnimation>)";
        /** @brief 역할 클립 이름을 파일로 잇는 셋입니다(도메인 안 상대 경로). */
        static constexpr const utf8* kSetPath = "paired/paired.animset.xml";

        /** @brief @p domain 에 역할 클립 둘 · 종료 상태 클립과 그 셋을 쓰고, `kDefXML` 의 정의를 돌려줍니다. 컴포넌트로 세션을 여는 테스트도 쓴다. */
        static shared_ptr<const PairedAnimationDef> writeAssets( ScopedScratchDomain& domain )
        {
            AnimationSet animationSet;
            for ( const utf8* pName : { "attacker", "victim", "idle" } ) // idle: 역할이 나갈 때 재생하는 상태(없으면 `play` 가 오류를 남긴다)
            {
                writeClip( domain, pName );
                StringBuilder<constant::buffer::kMax256> clipPath;
                clipPath.appendFormat( "paired/%#%#", pName, AnimationClip::kExtension );
                animationSet.setClip( pName, ScopedScratchDomain::makeID( clipPath.view() ).view() );
            }
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( kSetPath ), animationSet.saveToString() ).has_value() ); // 값을 돌려주는 함수라 REQUIRE 의 이른 return 을 쓰지 못한다
            shared_ptr<PairedAnimationDef> def = make_shared<PairedAnimationDef>();
            SW_EXPECT_TRUE( def->loadFromDetachedText( kDefXML, "rig" ) );
            return def;
        }

        /** @brief @p animator 에 `writeAssets` 가 쓴 셋을 겁니다. 역할 클립 · 종료 상태는 셋의 이름이다. */
        static void useAnimationSet( SkeletalAnimatorComponent& animator ) { animator.setAnimationSetPath( ScopedScratchDomain::makeID( kSetPath ).view() ); }

    private:
        /** @brief 사슬 스켈레톤의 1 초 클립(31 표본, 30 Hz)을 `testproject/paired/<name>.animclip` 에 씁니다. */
        static void writeClip( ScopedScratchDomain& domain, const utf8* pName )
        {
            const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( "raw" );
            SW_REQUIRE_TRUE( pCodec != nullptr );
            AnimationClip clip;
            SW_REQUIRE_TRUE( clip.compressFrom( PlayableTestUtil::makeChainRawClip( PlayableTestUtil::makeChainSkeleton( 2u ), 31u, 30.0f, 0.5f ), *pCodec, AnimationCodecSettings{}, nullptr ) );
            StringBuilder<constant::buffer::kMax512> pathText;
            pathText.appendFormat( "%#/%#%#", domain.makeDiskFolder( "paired" ).str(), pName, AnimationClip::kExtension );
            const optional<AbsolutePath> path = AbsolutePath::tryMake( pathText.view() );
            SW_REQUIRE_TRUE( path.has_value() );
            SW_REQUIRE_TRUE( clip.saveToFile( *path ) );
        }

    private:
        ScopedScratchDomain                _domain; ///< 클립 파일이 사는 도메인(매니저 · 세션보다 오래 산다 — 먼저 선언)
        GameObjectManager                  _manager;
        SkeletalAnimatorComponent*         _pAttacker;
        SkeletalAnimatorComponent*         _pVictim;
        unique_ptr<PairedAnimationSession> _session;
    };
} // namespace sw::test
