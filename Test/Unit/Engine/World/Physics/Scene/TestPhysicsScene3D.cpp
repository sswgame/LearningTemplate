// PhysicsScene3DTest — 3D 물리 씬의 용량 설정 · 임시 블록 폴백(감사 S-2), 캐릭터 속 바디 · 캐릭터끼리 막기, 캐릭터 일괄 이동 · 청크 결정성(PhysicsCharacterTest). 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/CollisionLayers.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestPhysicsScene3D )

using namespace sw;

namespace
{
    struct PhysicsScene3DTestInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        /** @brief 윗면이 y = 0 인 넓은 정적 바닥을 만듭니다. */
        static RigidBodyComponent* addFloor( GameObjectManager& manager )
        {
            return test::PhysicsTestBodies::addBox( manager, "Floor", float3{ 0.0f, -0.5f, 0.0f }, float3{ 20.0f, 0.5f, 20.0f }, PhysicsBodyType::Static );
        }

        /** @brief 발이 @p position 인 캐릭터를 만듭니다(속 바디는 기본값 그대로). */
        static CharacterControllerComponent* addWalker( GameObjectManager& manager, const utf8* pName, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            if ( pObject == nullptr )
                return nullptr;
            CharacterControllerComponent* pCharacter = pObject->addComponent<CharacterControllerComponent>();
            if ( pCharacter == nullptr )
                return nullptr;
            pCharacter->setLocalPosition( position );
            return pCharacter;
        }

        /**
         * @brief 청크 @p chunkCount 개로 캐릭터 무리를 일괄 이동하며 월드를 스텝하고, 끝 자리(캐릭터마다 · 상자)를 냅니다.
         * @details 캐릭터 24 명이 둘레에서 가운데의 동적 상자로 걸어 서로 밀고 상자를 민다 — 캐릭터끼리 · 바디 쓰기가 모두 든다.
         */
        static bool runCrowd( uint32 chunkCount, vector<float3>& outListPosition, float3& outCratePosition )
        {
            constexpr uint32        kCharacterCount  = 8; // 24 명은 반지름 2.4 m 에서 서로 막혀 고리가 되고 상자에 닿지 못한다 — 8 명이면 약 0.8 m 까지 좁혀 상자(x 0 ~ 1)를 민다
            constexpr float32       kRingRadius      = 4.0f;
            constexpr float32       kWalkSpeed       = 2.0f;
            constexpr float32       kFallSpeed       = -2.0f; // 바닥에 붙어 있게 아래로도 민다
            constexpr uint32        kStepCount       = 180;   // 3 초 — 둘레(4 m)에서 상자까지 걸어 닿고 민다
            const PhysicsSubsystem& system           = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
            PhysicsSettings         settings         = system.getSettings();
            settings._characterChunkCount            = chunkCount;
            const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
            if ( pScene == nullptr )
                return false;
            PhysicsBodyDesc3D floor;
            floor._listShape.push_back( PhysicsShapeDesc3D{} );
            floor._listShape[0]._type        = PhysicsShapeType3D::Box;
            floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
            floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
            floor._type                      = PhysicsBodyType::Static;
            PhysicsBodyDesc3D crate          = floor;
            crate._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
            crate._position                  = float3{ 0.5f, 0.5f, 0.0f }; // 가운데에서 비켜 둔다 — 둘레의 미는 힘이 서로 지우지 않게
            crate._type                      = PhysicsBodyType::Dynamic;
            crate._mass                      = 20.0f;
            if ( pScene->createBody( floor ).isValid() == false )
                return false;
            const PhysicsBodyHandle crateBody = pScene->createBody( crate );
            if ( crateBody.isValid() == false )
                return false;
            vector<PhysicsCharacterMove3D> listMove;
            for ( uint32 index = 0; index < kCharacterCount; ++index )
            {
                const float32          angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( kCharacterCount );
                const float3           direction{ MathUtil::cos( angle ), 0.0f, MathUtil::sin( angle ) };
                PhysicsCharacterDesc3D desc;
                desc._position                         = direction * kRingRadius + float3{ 0.0f, 0.05f, 0.0f };
                const PhysicsCharacterHandle character = pScene->createCharacter( desc );
                if ( character.isValid() == false )
                    return false;
                listMove.push_back( PhysicsCharacterMove3D{
                    character, direction * -kWalkSpeed + float3{ 0.0f, kFallSpeed, 0.0f }
                } );
            }
            for ( uint32 step = 0; step < kStepCount; ++step )
            {
                pScene->moveCharacters( listMove, kFrame );
                pScene->step( kFrame );
            }
            outListPosition.clear();
            for ( const PhysicsCharacterMove3D& move : listMove )
            {
                PhysicsCharacterState3D state{};
                if ( pScene->tryGetCharacterState( move._character, state ) == false )
                    return false;
                outListPosition.push_back( state._position );
            }
            quaternion crateRotation{};
            return pScene->tryGetBodyTransform( crateBody, outCratePosition, crateRotation );
        }

        static constexpr uint32 kBoxCount   = 4;
        static constexpr uint64 kFloorID    = 100;
        static constexpr uint64 kOtherRunID = 1000; ///< 다른 실행은 오브젝트 id 를 `kOtherRunID - 처음 id` 로 받는다(크기 차례도 뒤집힌다)

        /** @brief 처음 실행의 사용자 값 @p userData 가 이 실행에서 받는 값입니다. 다른 실행의 옮김은 제 역함수라 되돌릴 때도 같은 함수를 쓴다. */
        static uint64 toRunUserData( uint64 userData, bool bOtherRun ) { return bOtherRun ? kOtherRunID - userData : userData; }

        /** @brief 처음 실행의 사용자 값 → 이 실행의 사용자 값 표입니다(`restoreSimulationState` 인자 — 씬 스냅숏 복원이 내는 오브젝트 id 표 자리). */
        static unordered_map<uint64, uint64> makeStackUserDataMap( bool bOtherRun )
        {
            unordered_map<uint64, uint64> mapUserData;
            mapUserData[kFloorID] = toRunUserData( kFloorID, bOtherRun );
            for ( uint64 userData = 1; userData <= kBoxCount; ++userData )
            {
                mapUserData[userData] = toRunUserData( userData, bOtherRun );
            }
            return mapUserData;
        }

        /**
         * @brief 바닥 하나와 쌓은 동적 상자 넷을 짓고 모든 바디의 유지 이벤트를 듣습니다(처음 실행의 사용자 값: 바닥 100, 상자 1 ~ 4).
         * @param bOtherRun 참이면 다른 실행을 흉내 낸다. 바디 하나를 지었다 지운 뒤 상자를 거꾸로 짓고 사용자 값도 다르다(`toRunUserData`).
         *        Jolt 번호 · 엔진 핸들 · 오브젝트 id 가 모두 처음 씬과 달라 되돌리기가 사용자 값을 옮기고 바디를 다시 짓는다.
         */
        static bool createStack( IPhysicsScene3D& scene, bool bOtherRun, vector<PhysicsBodyHandle>& outListBox )
        {
            PhysicsBodyDesc3D floor;
            floor._listShape.push_back( PhysicsShapeDesc3D{} );
            floor._listShape[0]._type        = PhysicsShapeType3D::Box;
            floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
            floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
            floor._type                      = PhysicsBodyType::Static;
            floor._userData                  = toRunUserData( kFloorID, bOtherRun );
            if ( bOtherRun )
                scene.destroyBody( scene.createBody( floor ) );
            if ( scene.createBody( floor ).isValid() == false )
                return false;
            scene.setContactStayListener( floor._userData, true );
            outListBox.assign( kBoxCount, PhysicsBodyHandle{} );
            for ( uint32 order = 0; order < kBoxCount; ++order )
            {
                const uint32      index        = bOtherRun ? kBoxCount - 1 - order : order;
                PhysicsBodyDesc3D box          = floor;
                box._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
                box._position                  = float3{ 0.1f * static_cast<float32>( index ), 0.5f + 1.05f * static_cast<float32>( index ), 0.0f };
                box._type                      = PhysicsBodyType::Dynamic;
                box._mass                      = 1.0f;
                box._userData                  = toRunUserData( index + 1, bOtherRun );
                outListBox[index]              = scene.createBody( box );
                if ( outListBox[index].isValid() == false )
                    return false;
                scene.setContactStayListener( box._userData, true );
            }
            return true;
        }

        /** @brief 접촉 이벤트 하나를 실행과 무관하게 적은 것입니다(스텝 · 단계 · 처음 실행의 사용자 값 쌍, 작은 값이 앞). */
        struct ContactKey
        {
            uint32              _step{ 0 };
            PhysicsContactPhase _phase{ PhysicsContactPhase::Begin };
            uint64              _userDataLow{ 0 };
            uint64              _userDataHigh{ 0 };

            bool operator==( const ContactKey& other ) const
            {
                return _step == other._step && _phase == other._phase && _userDataLow == other._userDataLow && _userDataHigh == other._userDataHigh;
            }
            bool operator<( const ContactKey& other ) const
            {
                if ( _step != other._step )
                    return _step < other._step;
                if ( _phase != other._phase )
                    return static_cast<uint8>( _phase ) < static_cast<uint8>( other._phase );
                return _userDataLow != other._userDataLow ? _userDataLow < other._userDataLow : _userDataHigh < other._userDataHigh;
            }
        };

        /**
         * @brief @p stepCount 스텝을 돌며 스텝마다 상자 자리를 @p outListPosition 끝에, 접촉 이벤트를 @p outListContact 끝에 붙입니다.
         * @details 이벤트 순서는 바디 핸들 차례라 다시 지은 씬에서 다를 수 있다. 처음 실행의 사용자 값으로 적어 스텝 안에서 정렬한다.
         */
        static void stepAndRecord( IPhysicsScene3D& scene, const vector<PhysicsBodyHandle>& listBox, bool bOtherRun, uint32 stepCount, vector<float3>& outListPosition,
                                   vector<ContactKey>& outListContact )
        {
            for ( uint32 step = 0; step < stepCount; ++step )
            {
                scene.step( kFrame );
                for ( const PhysicsBodyHandle box : listBox )
                {
                    float3     position{};
                    quaternion rotation{};
                    (void)scene.tryGetBodyTransform( box, position, rotation );
                    outListPosition.push_back( position );
                }
                const size_t firstContact = outListContact.size();
                for ( const PhysicsContactEvent3D& event : scene.getContactEvents() )
                {
                    const uint64 userDataA = toRunUserData( event._userDataA, bOtherRun );
                    const uint64 userDataB = toRunUserData( event._userDataB, bOtherRun );
                    outListContact.push_back( ContactKey{ step, event._phase, MathUtil::min( userDataA, userDataB ), MathUtil::max( userDataA, userDataB ) } );
                }
                VectorUtil::sortRange( outListContact.begin() + static_cast<std::ptrdiff_t>( firstContact ), outListContact.end() );
            }
        }

        /** @brief 두 자리 목록에서 비트까지 같지 않은 칸 수입니다. */
        static uint32 countDiffering( const vector<float3>& listActual, const vector<float3>& listExpected )
        {
            uint32 differingCount = 0;
            for ( size_t index = 0; index < listActual.size(); ++index )
            {
                const bool bSame = listActual[index]._x == listExpected[index]._x && listActual[index]._y == listExpected[index]._y && listActual[index]._z == listExpected[index]._z;
                differingCount += bSame ? 0u : 1u;
            }
            return differingCount;
        }

        static constexpr uint32 kColumnCount = 4;
        static constexpr uint32 kLevelCount  = 6;

        /** @brief `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 와 같은 무너지는 상자 더미(바닥 + 4 열 × 6 층)를 같은 차례로 짓습니다. 사용자 값은 바닥 100, 상자 1 부터. */
        static bool createPile( IPhysicsScene3D& scene, vector<PhysicsBodyHandle>& outListCrate )
        {
            PhysicsBodyDesc3D floor;
            floor._listShape.push_back( PhysicsShapeDesc3D{} );
            floor._listShape[0]._type        = PhysicsShapeType3D::Box;
            floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
            floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
            floor._type                      = PhysicsBodyType::Static;
            floor._userData                  = kFloorID;
            if ( scene.createBody( floor ).isValid() == false )
                return false;
            outListCrate.clear();
            for ( uint32 column = 0; column < kColumnCount; ++column )
            {
                for ( uint32 level = 0; level < kLevelCount; ++level )
                {
                    PhysicsBodyDesc3D crate          = floor;
                    crate._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
                    crate._position                  = float3{ static_cast<float32>( column ) * 2.5f + static_cast<float32>( level ) * 0.3f, 0.5f + static_cast<float32>( level ), 0.0f };
                    crate._type                      = PhysicsBodyType::Dynamic;
                    crate._mass                      = 1.0f;
                    crate._userData                  = outListCrate.size() + 1;
                    outListCrate.push_back( scene.createBody( crate ) );
                    if ( outListCrate.back().isValid() == false )
                        return false;
                }
            }
            return true;
        }

        /** @brief @p stepCount 스텝을 돌며 스텝마다 상자 자리와 회전 성분을 @p outListValue 끝에 붙입니다. */
        static void stepAndRecord( IPhysicsScene3D& scene, const vector<PhysicsBodyHandle>& listCrate, uint32 stepCount, vector<float32>& outListValue )
        {
            for ( uint32 step = 0; step < stepCount; ++step )
            {
                scene.step( kFrame );
                for ( const PhysicsBodyHandle crate : listCrate )
                {
                    float3     position{};
                    quaternion rotation{};
                    (void)scene.tryGetBodyTransform( crate, position, rotation );
                    for ( const float32 value : { position._x, position._y, position._z, rotation._x, rotation._y, rotation._z, rotation._w } )
                    {
                        outListValue.push_back( value );
                    }
                }
            }
        }

        static unordered_map<uint64, uint64> makePileUserDataMap()
        {
            unordered_map<uint64, uint64> mapUserData;
            mapUserData[kFloorID] = kFloorID;
            for ( uint64 userData = 1; userData <= kColumnCount * kLevelCount; ++userData )
            {
                mapUserData[userData] = userData;
            }
            return mapUserData;
        }

        static constexpr uint32  kLinkCount   = 3;
        static constexpr uint64  kCharacterID = 50;
        static constexpr float32 kWalkSpeed   = 1.5f;

        static unordered_map<uint64, uint64> makeChainUserDataMap( bool bOtherRun )
        {
            unordered_map<uint64, uint64> mapUserData;
            for ( const uint64 userData : { kFloorID, kCharacterID, uint64{ 1 }, uint64{ 2 }, uint64{ 3 } } )
            {
                mapUserData[userData] = PhysicsScene3DTestInternal::toRunUserData( userData, bOtherRun );
            }
            return mapUserData;
        }

        /**
         * @brief 바닥, 비스듬히 매단 고리 셋(월드 → 고리 1 · 고리 1 → 고리 2 경첩, 고리 2 → 고리 3 거리), 사슬 쪽으로 걸어갈 캐릭터를 짓습니다(처음 실행의 사용자 값: 고리 1 ~ 3, 캐릭터 50, 바닥 100).
         * @param bOtherRun 참이면 사용자 값을 바꾸고 관절을 거꾸로 짓는다(Jolt 시스템 안 구속 차례가 달라진다). 바디 차례는 같다 — 관절이 걸린 바디는 다른 번호로 다시 짓지 못한다.
         */
        static bool createChain( IPhysicsScene3D& scene, bool bOtherRun, vector<PhysicsBodyHandle>& outListLink, PhysicsCharacterHandle& outCharacter )
        {
            PhysicsBodyDesc3D floor;
            floor._listShape.push_back( PhysicsShapeDesc3D{} );
            floor._listShape[0]._type        = PhysicsShapeType3D::Box;
            floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
            floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
            floor._type                      = PhysicsBodyType::Static;
            floor._userData                  = PhysicsScene3DTestInternal::toRunUserData( kFloorID, bOtherRun );
            if ( scene.createBody( floor ).isValid() == false )
                return false;
            outListLink.assign( kLinkCount, PhysicsBodyHandle{} );
            for ( uint32 index = 0; index < kLinkCount; ++index )
            {
                PhysicsBodyDesc3D link          = floor;
                link._listShape[0]._halfExtents = float3{ 0.2f, 0.4f, 0.2f };
                link._position                  = float3{ 0.3f * static_cast<float32>( index + 1 ), 3.5f - static_cast<float32>( index ), 0.0f };
                link._type                      = PhysicsBodyType::Dynamic;
                link._mass                      = 1.0f;
                link._userData                  = PhysicsScene3DTestInternal::toRunUserData( index + 1, bOtherRun );
                outListLink[index]              = scene.createBody( link );
                if ( outListLink[index].isValid() == false )
                    return false;
            }
            vector<PhysicsJointDesc3D> listJoint( kLinkCount );
            listJoint[0]._bodyA   = outListLink[0];
            listJoint[0]._anchor  = float3{ 0.0f, 4.0f, 0.0f };
            listJoint[0]._axis    = float3{ 0.0f, 0.0f, 1.0f };
            listJoint[0]._type    = PhysicsJointType::Hinge;
            listJoint[1]          = listJoint[0];
            listJoint[1]._bodyA   = outListLink[0];
            listJoint[1]._bodyB   = outListLink[1];
            listJoint[1]._anchor  = float3{ 0.45f, 3.0f, 0.0f };
            listJoint[2]._bodyA   = outListLink[1];
            listJoint[2]._bodyB   = outListLink[2];
            listJoint[2]._anchor  = float3{ 0.6f, 2.5f, 0.0f };
            listJoint[2]._anchorB = float3{ 0.9f, 1.5f, 0.0f };
            listJoint[2]._type    = PhysicsJointType::Distance;
            if ( bOtherRun )
                VectorUtil::reverse( listJoint );
            for ( const PhysicsJointDesc3D& joint : listJoint )
            {
                if ( scene.createJoint( joint ).isValid() == false )
                    return false;
            }
            PhysicsCharacterDesc3D character;
            character._position = float3{ -3.0f, 0.0f, 0.0f };
            character._userData = PhysicsScene3DTestInternal::toRunUserData( kCharacterID, bOtherRun );
            outCharacter        = scene.createCharacter( character );
            return outCharacter.isValid();
        }

        /** @brief @p stepCount 스텝 동안 캐릭터를 사슬 쪽으로 걸리고 스텝마다 고리 자리 · 캐릭터 자리를 @p outListPosition 끝에 붙입니다. */
        static void walkAndRecord( IPhysicsScene3D& scene, const vector<PhysicsBodyHandle>& listLink, PhysicsCharacterHandle character, uint32 stepCount, vector<float3>& outListPosition )
        {
            for ( uint32 step = 0; step < stepCount; ++step )
            {
                (void)scene.moveCharacter( character, float3{ kWalkSpeed, 0.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
                scene.step( PhysicsScene3DTestInternal::kFrame );
                for ( const PhysicsBodyHandle link : listLink )
                {
                    float3     position{};
                    quaternion rotation{};
                    (void)scene.tryGetBodyTransform( link, position, rotation );
                    outListPosition.push_back( position );
                }
                PhysicsCharacterState3D state{};
                (void)scene.tryGetCharacterState( character, state );
                outListPosition.push_back( state._position );
            }
        }
    };

    /** @brief 이 스레드가 켠 동안 새 힙 블록을 0xFF(float NaN) 로 채우는 할당 관찰자입니다 — 값을 정하지 않고 읽는 칸을 늘 드러낸다. */
    thread_local bool   t_bFillNewBlocks   = false;
    thread_local uint32 t_filledBlockCount = 0;

    void fillNewBlock( const void* pPointer, size_t size, MemoryTag )
    {
        if ( t_bFillNewBlocks == false )
            return;
        Memory::set( const_cast<void*>( pPointer ), 0xFF, size );
        ++t_filledBlockCount;
    }

    void ignoreFree( const void*, MemoryTag )
    {
    }

    constexpr Memory::AllocationListener kNaNFillListener{ &fillNewBlock, &ignoreFree };
} // namespace

/**
 * @brief [PhysicsScene3DTest] 3D 씬 용량(바디 · 쌍 · 접촉 수, 임시 블록 바이트)을 적지 않은 설정은 읽을 때 오류다 — 코드 기본값으로 채우지 않는다(감사 S-2)
 * @details 예전에는 네 값이 코드 상수(65536 · 65536 · 32768 · 16 MB)라 데이터로 바꿀 수 없었다.
 */
SW_TEST_CASE( PhysicsScene3DTest, MissingCapacityIsLoadError )
{
    // 빠진 칸은 반사의 `Min = 1` 이 먼저 거절한다(0 은 범위 밖) — validate 의 용량 검사까지 가지 않는다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    PhysicsSettings settings;
    SW_EXPECT_FALSE( settings.loadFromDetachedText( R"(<PhysicsSettings>
        <_listChannel><CollisionChannelDef _name="WorldDynamic" /></_listChannel><_listProfile><CollisionProfileDef _name="Default" _objectChannel="WorldDynamic" /></_listProfile>
        <_listMaterial><PhysicsMaterialDef _name="Default" /></_listMaterial>
    </PhysicsSettings>)" ) );
    SW_EXPECT_TRUE( settings.loadFromDetachedText( R"(<PhysicsSettings _maxBodyCount="1024" _maxBodyPairCount="1024" _maxContactCount="1024" _tempAllocatorBytes="65536" _maxDebrisBodyCount="64" _streamingFloorProbeDistance="1" _defaultMaterial="Default">
        <_listChannel><CollisionChannelDef _name="WorldDynamic" /></_listChannel><_listProfile><CollisionProfileDef _name="Default" _objectChannel="WorldDynamic" /></_listProfile>
        <_listMaterial><PhysicsMaterialDef _name="Default" /></_listMaterial>
        <_listGroundQueryLayer><item>Default</item></_listGroundQueryLayer>
    </PhysicsSettings>)" ) );
}

/** @brief [PhysicsScene3DTest] 재질 이름을 적지 않은 바디는 설정의 `_defaultMaterial` 밀도로 질량을 얻는다(목록 첫 재질이 아니다) */
SW_TEST_CASE( PhysicsScene3DTest, UnnamedMaterialUsesDefaultMaterial )
{
    const PhysicsSubsystem& system   = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    PhysicsSettings         settings = system.getSettings();
    SW_REQUIRE_TRUE( settings._listMaterial.size() >= 2 );
    const PhysicsMaterialDef& chosen = settings._listMaterial.back();
    SW_REQUIRE_TRUE( chosen._density != settings._listMaterial.front()._density );
    settings._defaultMaterial                = chosen._name;
    const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
    SW_REQUIRE_NOT_NULL( pScene.get() );

    PhysicsBodyDesc3D cube;
    cube._listShape.push_back( PhysicsShapeDesc3D{} );
    cube._listShape[0]._type        = PhysicsShapeType3D::Box;
    cube._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f }; // 부피 1 m3 — 질량 = 밀도
    cube._type                      = PhysicsBodyType::Dynamic;
    const PhysicsBodyHandle body    = pScene->createBody( cube );
    SW_REQUIRE_TRUE( body.isValid() );
    SW_EXPECT_NEAR( chosen._density, pScene->getBodyMass( body ), chosen._density * 1e-3f );
}

/**
 * @brief [PhysicsScene3DTest] 임시 블록보다 큰 스텝(깨어 있는 상자 더미)도 멈추지 않고 힙으로 이어 가며, 처음 넘친 스텝에 한 번 경고한다(감사 S-2)
 * @details 블록을 16 KB 로 줄이고 서로 닿은 상자 8×8×8 을 떨어뜨린다 — 접촉 제약 · 섬 · 갱신 문맥만으로 블록을 넘는다.
 *          예전 `TempAllocatorImpl` 은 넘치는 할당에서 `std::abort()` 였다(크기 16 MB 고정 — 이 테스트의 설정 필드도 없었다).
 */
SW_TEST_CASE( PhysicsScene3DTest, LargeActivePileDoesNotAbort )
{
    SW_EXPECT_LOG( "PhysicsScene.TempAllocatorFallback" );
    const PhysicsSubsystem& system           = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    PhysicsSettings         settings         = system.getSettings();
    settings._tempAllocatorBytes             = 16 * 1024;
    const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
    SW_REQUIRE_NOT_NULL( pScene.get() );

    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    vector<PhysicsBodyDesc3D> listDesc;
    PhysicsBodyDesc3D         floor;
    floor._listShape.push_back( box );
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    listDesc.push_back( floor );
    constexpr uint32 kSide = 8;
    for ( uint32 x = 0; x < kSide; ++x )
    {
        for ( uint32 y = 0; y < kSide; ++y )
        {
            for ( uint32 z = 0; z < kSide; ++z )
            {
                PhysicsBodyDesc3D crate;
                crate._listShape.push_back( box );
                crate._position = float3{ static_cast<float32>( x ), 0.5f + static_cast<float32>( y ), static_cast<float32>( z ) };
                listDesc.push_back( crate );
            }
        }
    }
    vector<PhysicsBodyHandle> listBody;
    pScene->createBodies( listDesc, listBody );
    SW_REQUIRE_EQUAL( listDesc.size(), listBody.size() );
    for ( uint32 step = 0; step < 10; ++step )
    {
        pScene->step( PhysicsScene3DTestInternal::kFrame );
    }
    SW_EXPECT_EQUAL( static_cast<uint32>( listDesc.size() ), pScene->getBodyCount() );
    float3     position{};
    quaternion rotation{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( listBody.back(), position, rotation ) );
    SW_EXPECT_TRUE( 0.0f < position._y && position._y < static_cast<float32>( kSide ) + 1.0f ); // 더미가 무너지지도 날아가지도 않았다
}

/**
 * @brief [PhysicsScene3DTest] 작은 씬을 호출 스레드에서 스텝해도(`_serialStepMaxActiveBodies`) 워커로 나눈 스텝과 비트까지 같다
 * @details 층마다 0.3 m 씩 비켜 쌓은 상자 여덟(위 일곱의 무게 중심이 맨 아래 상자 밖이다)이 바닥 위에서 기운다. 문턱 0 으로 만든 씬은
 *          같은 더미를 늘 워커(`JoltJobManager`)로 스텝한다. 워커 길을 도는 작은 씬은 이 케이스가 맡는다(다른 작은 씬은 모두 한 스레드로 돈다).
 */
SW_TEST_CASE( PhysicsScene3DTest, SerialStepMatchesWorkerStep )
{
    const auto simulate = []( uint32 serialStepMaxActiveBodies )
    {
        PhysicsSettings settings            = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().getSettings();
        settings._serialStepMaxActiveBodies = serialStepMaxActiveBodies;
        vector<float3>                    listPosition;
        const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
        if ( pScene == nullptr )
            return listPosition;
        PhysicsShapeDesc3D box;
        box._type        = PhysicsShapeType3D::Box;
        box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
        vector<PhysicsBodyDesc3D> listDesc;
        PhysicsBodyDesc3D         floor;
        floor._listShape.push_back( box );
        floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
        floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
        floor._type                      = PhysicsBodyType::Static;
        listDesc.push_back( floor );
        for ( uint32 level = 0; level < 8; ++level )
        {
            PhysicsBodyDesc3D crate;
            crate._listShape.push_back( box );
            crate._position = float3{ 0.3f * static_cast<float32>( level ), 0.5f + 1.01f * static_cast<float32>( level ), 0.0f };
            listDesc.push_back( crate );
        }
        vector<PhysicsBodyHandle> listBody;
        pScene->createBodies( listDesc, listBody );
        for ( uint32 step = 0; step < 120; ++step )
        {
            pScene->step( PhysicsScene3DTestInternal::kFrame );
        }
        for ( const PhysicsBodyHandle body : listBody )
        {
            float3     position{};
            quaternion rotation{};
            if ( pScene->tryGetBodyTransform( body, position, rotation ) )
                listPosition.push_back( position );
        }
        return listPosition;
    };
    const vector<float3> listSerial = simulate( 16 );
    const vector<float3> listWorker = simulate( 0 );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 9 ), listSerial.size() );
    SW_REQUIRE_EQUAL( listSerial.size(), listWorker.size() );
    uint32 mismatchCount = 0;
    for ( size_t index = 0; index < listSerial.size(); ++index )
    {
        const bool bSame = listSerial[index]._x == listWorker[index]._x && listSerial[index]._y == listWorker[index]._y && listSerial[index]._z == listWorker[index]._z;
        mismatchCount += bSame ? 0u : 1u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [PhysicsScene3DTest] 워커로 나눈 스텝은 Jolt 잡마다 이름별 계측 구간(`Task.Jolt.<이름>`)을 연다 — 워커가 돌았든 장벽이 직접 돌았든 든다
 * @details 예전에는 잡이 구간을 열지 않아 스텝이 길 때 충돌 찾기 · 풀이 · 천 가운데 무엇이 긴지 프로파일로 알 수 없었다.
 */
SW_TEST_CASE( PhysicsScene3DTest, WorkerStepOpensScopePerJoltJob )
{
    PhysicsSettings settings                 = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().getSettings();
    settings._serialStepMaxActiveBodies      = 0; // 작은 씬도 `JoltJobManager` 로 스텝한다
    const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D crate;
    crate._listShape.push_back( PhysicsShapeDesc3D{} );
    crate._listShape[0]._type        = PhysicsShapeType3D::Box;
    crate._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    SW_REQUIRE_TRUE( pScene->createBody( crate ).isValid() );

    FrameProfilerSubsystem&    profiler    = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
    const uint32               findSlot    = profiler.registerScope( "Task.Jolt.FindCollisions" );
    const uint32               gravitySlot = profiler.registerScope( "Task.Jolt.ApplyGravity" ); // `CreateJobs` 로 만드는 잡
    FrameProfilerEnableRequest request;
    request.set( profiler, true );
    profiler.endFrame(); // 앞선 표본을 비운다
    pScene->step( PhysicsScene3DTestInternal::kFrame );
    profiler.endFrame();
    SW_EXPECT_TRUE( profiler.getLastFrameCount( findSlot ) > 0 );
    SW_EXPECT_TRUE( profiler.getLastFrameCount( gravitySlot ) > 0 );
    request.set( profiler, false );
}

/**
 * @brief [PhysicsCharacterTest] 캐릭터 속 바디는 제 넓은 단계에 있어도 게임 질의와 동적 바디에는 그대로 걸리고, 제 캐릭터의 이동은 막지 않는다
 * @details 변이: 동적 바디가 속 바디의 넓은 단계를 훑지 않으면 상자가 캐릭터를 뚫고 떨어지고, 캐릭터 질의가 훑으면 제 속 바디에 막혀 걷지 못한다.
 */
SW_TEST_CASE( PhysicsCharacterTest, InnerBodyBlocksBodiesAndQueriesButNotItsCharacter )
{
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const PhysicsCharacterDesc3D desc;
    const PhysicsCharacterHandle character = pScene->createCharacter( desc );
    SW_REQUIRE_TRUE( character.isValid() );
    PhysicsCastHit3D hit;
    SW_EXPECT_TRUE( pScene->raycast( float3{ -5.0f, 0.9f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) );
    SW_EXPECT_NEAR( 5.0f - desc._radius, hit._distance, 0.02f );

    PhysicsBodyDesc3D crate;
    crate._listShape.push_back( PhysicsShapeDesc3D{} );
    crate._listShape[0]._type        = PhysicsShapeType3D::Box;
    crate._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    crate._position                  = float3{ 0.0f, 3.0f, 0.0f };
    crate._type                      = PhysicsBodyType::Dynamic;
    crate._bLockRotation             = true; // 둥근 머리에서 굴러떨어지지 않게
    const PhysicsBodyHandle body     = pScene->createBody( crate );
    SW_REQUIRE_TRUE( body.isValid() );
    for ( uint32 step = 0; step < 90; ++step )
    {
        pScene->step( Internal::kFrame );
    }
    float3     position{};
    quaternion rotation{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( body, position, rotation ) );
    SW_EXPECT_TRUE( position._y > 2.0f * ( desc._halfHeight + desc._radius ) ); // 캐릭터 머리(1.8 m) 위에 얹혔다
    pScene->destroyBody( body );

    for ( uint32 step = 0; step < 60; ++step )
    {
        (void)pScene->moveCharacter( character, float3{ 2.0f, 0.0f, 0.0f }, Internal::kFrame, CharacterMotionPass::Live );
    }
    PhysicsCharacterState3D state{};
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( character, state ) );
    SW_EXPECT_NEAR( 2.0f, state._position._x, 0.05f );
}

/**
 * @brief [PhysicsCharacterTest] 일괄 이동(`moveCharacters`)은 칸마다 `moveCharacter` 와 같은 결과이고, 청크 수(1 · 4 · 8)와 관계없이 비트까지 같다(감사 S-8)
 * @details 청크는 작업 풀이 나눠 돈다. 캐릭터끼리는 단계 앞 사본을 보고 바디에 주는 힘은 단계 끝에 목록 차례로 주므로, 서로 밀고 상자를 미는 무리도
 *          나누는 방법이 결과를 바꾸지 않는다(예전: 한 스레드로 차례로 돌았다).
 */
SW_TEST_CASE( PhysicsCharacterTest, BatchMoveEqualsOneByOne )
{
    vector<float3> listReference;
    float3         crateReference{};
    SW_REQUIRE_TRUE( PhysicsScene3DTestInternal::runCrowd( 1, listReference, crateReference ) );
    SW_EXPECT_TRUE( MathUtil::abs( crateReference._x - 0.5f ) + MathUtil::abs( crateReference._z ) > 0.01f ); // 무리가 상자를 밀었다(바디 쓰기 경로를 탔다)
    for ( const uint32 chunkCount : { 4u, 8u } )
    {
        vector<float3> listPosition;
        float3         cratePosition{};
        SW_REQUIRE_TRUE( PhysicsScene3DTestInternal::runCrowd( chunkCount, listPosition, cratePosition ) );
        SW_REQUIRE_EQUAL( listReference.size(), listPosition.size() );
        for ( size_t index = 0; index < listPosition.size(); ++index )
        {
            SW_EXPECT_TRUE( listPosition[index] == listReference[index] );
        }
        SW_EXPECT_TRUE( cratePosition == crateReference );
    }

    // 서로 닿지 않는 둘은 하나씩 옮긴 것과 같다.
    const PhysicsSubsystem&           system  = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pSingle = system.createScene3D();
    const unique_ptr<IPhysicsScene3D> pBatch  = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pSingle.get() );
    SW_REQUIRE_NOT_NULL( pBatch.get() );
    PhysicsCharacterDesc3D desc;
    desc._position                       = float3{ -2.0f, 0.0f, 0.0f };
    const PhysicsCharacterHandle singleA = pSingle->createCharacter( desc );
    const PhysicsCharacterHandle batchA  = pBatch->createCharacter( desc );
    desc._position                       = float3{ 2.0f, 0.0f, 0.0f };
    const PhysicsCharacterHandle singleB = pSingle->createCharacter( desc );
    const PhysicsCharacterHandle batchB  = pBatch->createCharacter( desc );
    const float3                 velocityA{ 1.0f, 0.0f, 0.5f };
    const float3                 velocityB{ -1.0f, 0.0f, 0.0f };
    const PhysicsCharacterMove3D arrMove[] = {
        {batchA, velocityA},
        {batchB, velocityB}
    };
    for ( uint32 step = 0; step < 30; ++step )
    {
        (void)pSingle->moveCharacter( singleA, velocityA, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
        (void)pSingle->moveCharacter( singleB, velocityB, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
        pBatch->moveCharacters( arrMove, PhysicsScene3DTestInternal::kFrame );
    }
    PhysicsCharacterState3D single{};
    PhysicsCharacterState3D batch{};
    SW_REQUIRE_TRUE( pSingle->tryGetCharacterState( singleA, single ) );
    SW_REQUIRE_TRUE( pBatch->tryGetCharacterState( batchA, batch ) );
    SW_EXPECT_TRUE( single._position == batch._position );
    SW_REQUIRE_TRUE( pSingle->tryGetCharacterState( singleB, single ) );
    SW_REQUIRE_TRUE( pBatch->tryGetCharacterState( batchB, batch ) );
    SW_EXPECT_TRUE( single._position == batch._position );
}

/**
 * @brief [PhysicsCharacterTest] 일괄 이동의 임시 블록은 함께 도는 구간 수만큼만 생긴다 — 프레임마다 다른 워커가 집어도 늘지 않는다
 * @details 청크 2 개면 많아야 둘이다. 예전에는 블록이 스레드마다 하나라 캐릭터가 몇 명뿐인 씬도 워커 수만큼(약 3.6 MB) 쌓였다. 변이: 빌린 블록을 돌려놓지 않거나 스레드마다 두면 진다.
 */
SW_TEST_CASE( PhysicsCharacterTest, BatchMoveBlocksFollowConcurrencyNotWorkers )
{
    using Internal            = PhysicsScene3DTestInternal;
    MemoryProfiler* pProfiler = test::TestRunner::findRunMemoryProfiler();
    SW_REQUIRE_NOT_NULL( pProfiler );
    constexpr uint32 kCharacterCount = 8;
    constexpr uint32 kBlockBytes     = static_cast<uint32>( 4 * constant::memory::kBytesPerMegabyte ); // 씬의 다른 할당에 묻히지 않는 크기
    PhysicsSettings  settings        = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().getSettings();
    settings._characterChunkCount     = 2;
    settings._characterChunkTempBytes = kBlockBytes;
    const ScopedMemoryTag             memoryScope{ MemoryTag::Physics }; // 병렬 본문도 이 태그를 잇는다
    const unique_ptr<IPhysicsScene3D> pScene = PhysicsBackend::createScene3D( settings );
    SW_REQUIRE_NOT_NULL( pScene.get() );
    vector<PhysicsCharacterMove3D> listMove;
    for ( uint32 index = 0; index < kCharacterCount; ++index )
    {
        PhysicsCharacterDesc3D desc;
        desc._position                         = float3{ 3.0f * static_cast<float32>( index ), 0.0f, 0.0f };
        const PhysicsCharacterHandle character = pScene->createCharacter( desc );
        SW_REQUIRE_TRUE( character.isValid() );
        listMove.push_back( PhysicsCharacterMove3D{
            character, float3{ 0.0f, 0.0f, 1.0f }
        } );
    }
    const bool bWasTracking = pProfiler->isTrackingEnabled();
    pProfiler->setTrackingEnabled( true );
    const uint64 bytesBefore = pProfiler->getStats( MemoryTag::Physics )._currentAllocatedBytes;
    for ( uint32 step = 0; step < 200; ++step )
    {
        pScene->moveCharacters( listMove, Internal::kFrame );
    }
    const uint64 bytesAfter = pProfiler->getStats( MemoryTag::Physics )._currentAllocatedBytes;
    pProfiler->setTrackingEnabled( bWasTracking );
    SW_EXPECT_TRUE( bytesAfter >= bytesBefore + kBlockBytes ); // 블록을 이 태그로 세고 있다
    SW_EXPECT_TRUE( bytesAfter < bytesBefore + 3u * uint64{ kBlockBytes } );
}

/**
 * @brief [PhysicsCharacterTest] 일괄 이동도 디딘 동적 바디를 무게로 누른다 — 떠 있는(중력 0) 판이 내려가고, 되감아 다시 돌리는 이동은 누르지 않는다
 * @details 확정은 청크가 적은 "동적 바디에 닿았다" 표시가 선 캐릭터에만 힘을 셈한다. 변이: 그 표시가 디딘 바디를 빠뜨리면 판이 제자리다.
 */
SW_TEST_CASE( PhysicsCharacterTest, BatchMovePressesTheDynamicGround )
{
    using Internal                 = PhysicsScene3DTestInternal;
    const PhysicsSubsystem& system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    float32                 arrPlateHeight[2]{};
    for ( uint32 run = 0; run < 2; ++run )
    {
        const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
        SW_REQUIRE_NOT_NULL( pScene.get() );
        PhysicsBodyDesc3D plate;
        plate._listShape.push_back( PhysicsShapeDesc3D{} );
        plate._listShape[0]._type         = PhysicsShapeType3D::Box;
        plate._listShape[0]._halfExtents  = float3{ 2.0f, 0.1f, 2.0f };
        plate._position                   = float3{ 0.0f, -0.1f, 0.0f };
        plate._type                       = PhysicsBodyType::Dynamic;
        plate._mass                       = 100.0f;
        plate._gravityFactor              = 0.0f;
        const PhysicsBodyHandle plateBody = pScene->createBody( plate );
        SW_REQUIRE_TRUE( plateBody.isValid() );
        const PhysicsCharacterHandle character = pScene->createCharacter( PhysicsCharacterDesc3D{} );
        const PhysicsCharacterMove3D arrMove[] = {
            { character, float3{ 0.0f, -2.0f, 0.0f } }
        };
        for ( uint32 step = 0; step < 30; ++step )
        {
            if ( run == 0 )
                pScene->moveCharacters( arrMove, Internal::kFrame );
            else
                (void)pScene->moveCharacter( character, arrMove[0]._velocity, Internal::kFrame, CharacterMotionPass::Replay );
            pScene->step( Internal::kFrame );
        }
        float3     platePosition{};
        quaternion plateRotation{};
        SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( plateBody, platePosition, plateRotation ) );
        arrPlateHeight[run] = platePosition._y;
    }
    SW_EXPECT_TRUE( arrPlateHeight[0] < -0.1f - 0.05f );
    SW_EXPECT_NEAR( -0.1f, arrPlateHeight[1], 0.01f );
}

/**
 * @brief [PhysicsCharacterTest] 캐릭터끼리 막기의 격자는 순간이동 · 크기 바꾸기 · 지우기를 따라간다 — 옮긴 자리에서 막고 떠난 자리에서 막지 않는다
 * @details 상대는 격자에서 먼저 거른다. 격자가 사본을 따라가지 못하면 옛 셀에만 남아 새 자리의 캐릭터를 뚫고 지나간다.
 */
SW_TEST_CASE( PhysicsCharacterTest, SnapshotGridFollowsTeleportResizeAndDestroy )
{
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsCharacterDesc3D       desc;
    const PhysicsCharacterHandle walker  = pScene->createCharacter( desc );
    desc._position                       = float3{ 50.0f, 0.0f, 0.0f };
    const PhysicsCharacterHandle blocker = pScene->createCharacter( desc );
    for ( uint32 index = 0; index < 64; ++index ) // 격자에 다른 셀들도 채운다
    {
        const uint32 gridRow = index / 8;
        desc._position       = float3{ -10.0f - 2.0f * static_cast<float32>( index % 8 ), 0.0f, 10.0f + 2.0f * static_cast<float32>( gridRow ) };
        SW_REQUIRE_TRUE( pScene->createCharacter( desc ).isValid() );
    }

    const auto walk = [&pScene, walker]()
    {
        pScene->setCharacterPosition( walker, float3{} );
        for ( uint32 step = 0; step < 120; ++step )
        {
            (void)pScene->moveCharacter( walker, float3{ 2.0f, 0.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
        }
        PhysicsCharacterState3D state{};
        SW_EXPECT_TRUE( pScene->tryGetCharacterState( walker, state ) );
        return state._position._x;
    };
    constexpr float32 kTolerance = 0.1f;
    SW_EXPECT_TRUE( walk() > 3.5f ); // 상대는 멀다 — 4 m 를 걷는다

    pScene->setCharacterPosition( blocker, float3{ 2.5f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( walk() < 2.5f - 2.0f * desc._radius + kTolerance ); // 옮긴 자리에서 막는다

    SW_REQUIRE_TRUE( pScene->setCharacterSize( blocker, 1.0f, desc._halfHeight ) );
    SW_EXPECT_TRUE( walk() < 1.5f - desc._radius + kTolerance ); // 커진 몸이 더 앞에서 막는다

    pScene->setCharacterPosition( blocker, float3{ 50.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( walk() > 3.5f ); // 떠난 자리에서 막지 않는다

    pScene->setCharacterPosition( blocker, float3{ 2.5f, 0.0f, 0.0f } );
    pScene->destroyCharacter( blocker );
    SW_EXPECT_TRUE( walk() > 3.5f ); // 지운 캐릭터는 막지 않는다
}

/**
 * @brief [PhysicsCharacterTest] 결함: 캐릭터 하나를 지울 때마다 캐릭터끼리 막기의 칸 목록을 한 칸씩 당겨, 지우는 수 × 남은 수만큼 옮겼다(8000 명에서 한 프레임에 수백을 지우면 프레임이 끊긴다)
 *        — 지운 칸은 비워 두었다가 절반 넘게 비면 한 번에 당긴다. 당긴 뒤에도 가운데에 만든 캐릭터 · 살아남은 캐릭터 · 새로 만든 캐릭터가 막고, 지운 캐릭터는 막지 않는다
 * @details 막는 캐릭터를 무리 가운데에 만들어 당길 때 그 칸의 자리가 바뀌게 한다. 무리 64 명 가운데 48 명을 지우면 그 사이에 당기기가 돈다.
 */
SW_TEST_CASE( PhysicsCharacterTest, SnapshotSurvivesBulkDestroy )
{
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsCharacterDesc3D         desc;
    const PhysicsCharacterHandle   walker = pScene->createCharacter( desc );
    vector<PhysicsCharacterHandle> listCrowd;
    constexpr uint32               kCrowdCount   = 64;
    constexpr uint32               kDestroyCount = 48;
    const auto                     addCrowd      = [&pScene, &desc, &listCrowd]( uint32 firstIndex, uint32 endIndex )
    {
        for ( uint32 index = firstIndex; index < endIndex; ++index )
        {
            const uint32 gridRow = index / 8;
            desc._position       = float3{ -10.0f - 2.0f * static_cast<float32>( index % 8 ), 0.0f, 10.0f + 2.0f * static_cast<float32>( gridRow ) };
            listCrowd.push_back( pScene->createCharacter( desc ) );
        }
    };
    addCrowd( 0, kCrowdCount / 2 );
    desc._position                       = float3{ 2.5f, 0.0f, 0.0f };
    const PhysicsCharacterHandle blocker = pScene->createCharacter( desc ); // 무리 가운데에 든 칸 — 당기면 자리가 바뀐다
    addCrowd( kCrowdCount / 2, kCrowdCount );

    const auto walk = [&pScene, walker]()
    {
        pScene->setCharacterPosition( walker, float3{} );
        for ( uint32 step = 0; step < 120; ++step )
        {
            (void)pScene->moveCharacter( walker, float3{ 2.0f, 0.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
        }
        PhysicsCharacterState3D state{};
        SW_EXPECT_TRUE( pScene->tryGetCharacterState( walker, state ) );
        return state._position._x;
    };
    constexpr float32 kTolerance = 0.1f;
    const float32     blockedX   = 2.5f - 2.0f * desc._radius + kTolerance;
    SW_EXPECT_TRUE( walk() < blockedX );

    for ( uint32 index = 0; index < kDestroyCount; ++index )
    {
        pScene->destroyCharacter( listCrowd[index] );
    }
    SW_EXPECT_TRUE( walk() < blockedX ); // 당긴 뒤에도 가운데에 만든 캐릭터가 막는다

    pScene->destroyCharacter( blocker );
    SW_EXPECT_TRUE( walk() > 3.5f ); // 지운 캐릭터는 막지 않는다

    pScene->setCharacterPosition( listCrowd[kCrowdCount - 1], float3{ 2.5f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( walk() < blockedX ); // 살아남은 캐릭터가 옮긴 자리에서 막는다
    pScene->destroyCharacter( listCrowd[kCrowdCount - 1] );
    SW_EXPECT_TRUE( walk() > 3.5f );

    desc._position = float3{ 2.5f, 0.0f, 0.0f };
    SW_REQUIRE_TRUE( pScene->createCharacter( desc ).isValid() );
    SW_EXPECT_TRUE( walk() < blockedX ); // 당긴 뒤에 만든 캐릭터도 막는다
}

/**
 * @brief [PhysicsScene3DTest] 마주 걷는 캐릭터 둘은 서로 막혀 지나치지 않는다(감사 S-7 — 씬의 캐릭터 대 캐릭터 충돌)
 * @details 3 m 떨어진 둘이 2 m/s 로 1.5 초 걸으면 막는 것이 없을 때 자리를 바꾼다(예전: 캐릭터는 이동 질의로만 세계를 보고 다른 캐릭터는 바디가 아니었다).
 */
SW_TEST_CASE( PhysicsScene3DTest, CharactersWalkingTowardKeepApart )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    CharacterControllerComponent* pLeft  = Internal::addWalker( manager, "Left", float3{ -1.5f, 0.05f, 0.0f } );
    CharacterControllerComponent* pRight = Internal::addWalker( manager, "Right", float3{ 1.5f, 0.05f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pLeft );
    SW_REQUIRE_NOT_NULL( pRight );
    manager.beginPlay();
    pLeft->setMoveVelocity( float3{ 2.0f, 0.0f, 0.0f } );
    pRight->setMoveVelocity( float3{ -2.0f, 0.0f, 0.0f } );
    for ( uint32 frame = 0; frame < 90; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        SW_REQUIRE_TRUE( pLeft->getSimulatedPosition()._x < pRight->getSimulatedPosition()._x );
    }
    const float32 gap = pRight->getSimulatedPosition()._x - pLeft->getSimulatedPosition()._x;
    SW_EXPECT_TRUE( gap > 2.0f * pLeft->getRadius() - 0.05f ); // 캡슐 둘이 겹치지 않았다
}

/**
 * @brief [PhysicsScene3DTest] 캐릭터가 트리거를 걸어 지나가면 트리거 바디에 시작 · 끝이 한 번씩 난다(감사 S-7 — 기본 속 바디)
 * @details 예전 기본(`_bInnerBody` 꺼짐)은 캐릭터가 월드에 바디가 없어 트리거에 잡히지 않았다(시작 0).
 */
SW_TEST_CASE( PhysicsScene3DTest, CharacterTriggersBeginAndEnd )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    GameObject* pZone = manager.createGameObject( hashed_string( "Zone" ) );
    SW_REQUIRE_NOT_NULL( pZone );
    RigidBodyComponent* pTrigger = pZone->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 1.0f, 2.0f };
    pTrigger->setShape( box );
    pTrigger->setBodyType( PhysicsBodyType::Static );
    pTrigger->setTrigger( true );
    pTrigger->setLayer( hashed_string( "Trigger" ) );
    pTrigger->setLocalPosition( float3{ 0.0f, 1.0f, 0.0f } );
    CharacterControllerComponent* pWalker = Internal::addWalker( manager, "Walker", float3{ -3.0f, 0.05f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pWalker );
    const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    manager.beginPlay();
    pWalker->setMoveVelocity( float3{ 3.0f, 0.0f, 0.0f } );
    uint32 begin = 0;
    uint32 end   = 0;
    for ( uint32 frame = 0; frame < 120; ++frame ) // 2 초 — x = -3 에서 x = 3 까지 트리거(x 는 -0.5 ~ 0.5)를 지나친다
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        begin += test::PhysicsTestBodies::countPhase( physics.getContacts().getFrameEvents3D(), pTrigger->getBodyHandle(), PhysicsContactPhase::Begin );
        end += test::PhysicsTestBodies::countPhase( physics.getContacts().getFrameEvents3D(), pTrigger->getBodyHandle(), PhysicsContactPhase::End );
    }
    SW_EXPECT_TRUE( pWalker->getSimulatedPosition()._x > 1.0f ); // 트리거에 막히지 않았다
    SW_EXPECT_EQUAL( 1u, begin );
    SW_EXPECT_EQUAL( 1u, end );
}

/**
 * @brief [PhysicsCharacterTest] 캐릭터끼리 막기는 씬의 레이어 표를 본다 — 표가 막지 않는 두 레이어의 캐릭터는 마주 걸어 서로 지나친다
 * @details 예전에는 캐릭터 대 캐릭터가 레이어 표를 보지 않아 통과시킬 레이어(유령 · 같은 편 겹침)도 늘 막혔다. 변이: `CollideCharacter` 의 레이어 검사를 빼면 자리가 바뀌지 않는다.
 */
SW_TEST_CASE( PhysicsCharacterTest, CharactersOnNonCollidingLayersPassThrough )
{
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    CollisionLayers layers;
    layers.setLayerCollision( 1, 2, false );
    pScene->setLayerCollision( layers );
    PhysicsCharacterDesc3D desc;
    desc._layer                            = 1;
    desc._position                         = float3{ -1.5f, 0.0f, 0.0f };
    const PhysicsCharacterHandle left      = pScene->createCharacter( desc );
    desc._layer                            = 2;
    desc._position                         = float3{ 1.5f, 0.0f, 0.0f };
    const PhysicsCharacterHandle right     = pScene->createCharacter( desc );
    const PhysicsCharacterMove3D arrMove[] = {
        { left,  float3{ 2.0f, 0.0f, 0.0f }},
        {right, float3{ -2.0f, 0.0f, 0.0f }}
    };
    for ( uint32 step = 0; step < 90; ++step )
    {
        pScene->moveCharacters( arrMove, PhysicsScene3DTestInternal::kFrame );
    }
    PhysicsCharacterState3D leftState{};
    PhysicsCharacterState3D rightState{};
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( left, leftState ) );
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( right, rightState ) );
    SW_EXPECT_TRUE( leftState._position._x > rightState._position._x ); // 자리를 바꿨다
}

/**
 * @brief [PhysicsCharacterTest] 캐릭터는 턱 높이보다 낮은 다른 캐릭터를 걸어서 올라서지 않고, 위에서 내려오면 그 위에 서며 걸어 내려오면 바닥에 붙는다
 * @details 상대의 키는 0.24 m 로 턱 높이(0.3 m)보다 낮다. 변이: Jolt overlay `no-step-up-on-characters.patch` 를 빼면 걷는 쪽이 상대를 타고 넘는다.
 */
SW_TEST_CASE( PhysicsCharacterTest, CharactersAreNotStairStepped )
{
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type        = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( floor ).isValid() );
    PhysicsCharacterDesc3D       desc;
    const PhysicsCharacterHandle walker  = pScene->createCharacter( desc );
    desc._position                       = float3{ 1.0f, 0.0f, 0.0f };
    desc._radius                         = 0.1f;
    desc._halfHeight                     = 0.02f;
    const PhysicsCharacterHandle blocker = pScene->createCharacter( desc );
    SW_REQUIRE_TRUE( walker.isValid() );
    SW_REQUIRE_TRUE( blocker.isValid() );

    for ( uint32 step = 0; step < 120; ++step ) // 2 초 — 막는 것이 없으면 4 m 를 걷는다
    {
        (void)pScene->moveCharacter( walker, float3{ 2.0f, -2.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
    }
    PhysicsCharacterState3D state{};
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( walker, state ) );
    SW_EXPECT_TRUE( state._position._x > 0.4f ); // 상대에게는 닿았다
    SW_EXPECT_TRUE( state._position._x < 1.0f ); // 넘어가지 않았다
    SW_EXPECT_TRUE( state._position._y < 0.1f ); // 올라타지 않았다

    pScene->setCharacterPosition( walker, float3{ 1.0f, 0.6f, 0.0f } );
    for ( uint32 step = 0; step < 60; ++step )
    {
        (void)pScene->moveCharacter( walker, float3{ 0.0f, -2.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
    }
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( walker, state ) );
    SW_EXPECT_TRUE( state._position._y > 0.2f ); // 바닥까지 지나치지 않고 상대 위에 섰다

    // 아래로 미는 속도 없이 걸어 내려온다 — 바닥에 붙지 않으면 상대 윗면 높이에 뜬 채 남는다.
    for ( uint32 step = 0; step < 60; ++step )
    {
        (void)pScene->moveCharacter( walker, float3{ 2.0f, 0.0f, 0.0f }, PhysicsScene3DTestInternal::kFrame, CharacterMotionPass::Live );
    }
    SW_REQUIRE_TRUE( pScene->tryGetCharacterState( walker, state ) );
    SW_EXPECT_TRUE( state._position._x > 1.5f );
    SW_EXPECT_TRUE( state._position._y < 0.1f );
}

/**
 * @brief [PhysicsCharacterTest] 캡슐 높이 조정은 까닭마다 더해지고, 다음 물리 프레임에 캐릭터를 다시 짓지 않고 판정 캡슐만 바꾸고, 지은 반 높이 칸은 그대로 둔다
 * @details 예전에는 늪에 빠진 캐릭터의 캡슐이 지면에 남아 빠진 몸 위 허공도 맞았다(키를 바꾸려면 반 높이 칸을 고쳐 캐릭터를 다시 지어야 했다). 변이: `bResize` 를 빼면 반 높이가 그대로라 첫 단언이 진다.
 */
SW_TEST_CASE( PhysicsCharacterTest, HeightOffsetResizesTheCapsuleInPlace )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    CharacterControllerComponent* pWalker = Internal::addWalker( manager, "Sinker", float3{ 0.0f, 0.05f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pWalker );
    manager.beginPlay();
    manager.update( GameSeconds{ Internal::kFrame } );
    const float32 authored = pWalker->getHalfHeight();
    const float32 before   = pWalker->getScaledCapsule()._halfHeight;

    pWalker->setHeightOffset( CharacterHeightSource::Sink, -0.4f );
    manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_NEAR( before - 0.2f, pWalker->getScaledCapsule()._halfHeight, 1.0e-4f );
    SW_EXPECT_EQUAL( authored, pWalker->getHalfHeight() ); // 지은 칸은 그대로

    // 굽을 신은 채 늪에서 나오면 굽의 높이만 남는다 — 까닭 하나의 0 이 다른 까닭의 값을 지우지 않는다.
    pWalker->setHeightOffset( CharacterHeightSource::FootLift, 0.1f );
    manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_NEAR( before - 0.15f, pWalker->getScaledCapsule()._halfHeight, 1.0e-4f );
    pWalker->setHeightOffset( CharacterHeightSource::Sink, 0.0f );
    manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_NEAR( before + 0.05f, pWalker->getScaledCapsule()._halfHeight, 1.0e-4f );

    pWalker->setHeightOffset( CharacterHeightSource::FootLift, 0.0f );
    manager.update( GameSeconds{ Internal::kFrame } );
    SW_EXPECT_NEAR( before, pWalker->getScaledCapsule()._halfHeight, 1.0e-4f );
}

/**
 * @brief [PhysicsCharacterTest] 걷는 동안 몸(회전)을 돌려도 걸은 만큼 간다 — 회전만 바뀐 트랜스폼을 옮긴 것으로 보지 않는다
 * @details 그린 자리는 두 스텝 사이라(스텝과 프레임이 같으면 지난 스텝 자리), 예전에는 몸을 돌리는 프레임마다 캐릭터가 그린 자리로 되돌아가 도는 동안 제자리였다.
 *          변이: `syncCharacterBody` 의 같은 자리 검사를 빼면 도는 쪽이 가지 못한다.
 */
SW_TEST_CASE( PhysicsCharacterTest, TurningDoesNotPullTheWalkerBack )
{
    using Internal = PhysicsScene3DTestInternal;
    float32 arrDistance[2]{};
    for ( uint32 run = 0; run < 2; ++run )
    {
        GameObjectManager manager;
        SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
        CharacterControllerComponent* pWalker = Internal::addWalker( manager, "Turner", float3{ 0.0f, 0.05f, 0.0f } );
        SW_REQUIRE_NOT_NULL( pWalker );
        manager.beginPlay();
        manager.update( GameSeconds{ Internal::kFrame } );
        pWalker->setMoveVelocity( float3{ 0.0f, 0.0f, 3.0f } );
        for ( uint32 frame = 0; frame < 30; ++frame )
        {
            if ( run == 1 )
                pWalker->setLocalRotation( float3{ 0.0f, 0.05f * static_cast<float32>( frame + 1u ), 0.0f } );
            manager.update( GameSeconds{ Internal::kFrame } );
        }
        arrDistance[run] = pWalker->getSimulatedPosition()._z;
    }
    SW_EXPECT_TRUE( arrDistance[0] > 1.0f );
    SW_EXPECT_NEAR( arrDistance[0], arrDistance[1], 1.0e-3f );
}

/**
 * @brief [PhysicsScene3DTest] 보간하는 동적 바디의 회전만 쓴 코드는 자리를, 자리만 쓴 코드는 회전을 되돌리지 않는다 — 쓰지 않은 몫은 시뮬레이션의 것이다
 * @details 그린 자세는 두 스텝 사이라(스텝과 프레임이 같으면 지난 스텝 자세) 예전에는 한 몫만 써도 통째로 바디에 옮겨, 회전을 쓰는 동안 바디가 허공에 멈췄다.
 */
SW_TEST_CASE( PhysicsScene3DTest, PartialTransformWritesKeepTheSimulatedRest )
{
    using Internal = PhysicsScene3DTestInternal;
    float3  arrFinalPosition[3]{};
    float32 arrFinalYaw[3]{};
    for ( uint32 run = 0; run < 3; ++run )
    {
        GameObjectManager   manager;
        RigidBodyComponent* pBody = manager.createGameObject( hashed_string( "Falling" ) )->addComponent<RigidBodyComponent>();
        PhysicsShapeDesc3D  ball;
        ball._type   = PhysicsShapeType3D::Sphere;
        ball._radius = 0.25f;
        pBody->setShape( ball );
        pBody->setBodyType( PhysicsBodyType::Dynamic );
        pBody->setLocalPosition( float3{ 0.0f, 50.0f, 0.0f } );
        manager.beginPlay();
        manager.update( GameSeconds{ Internal::kFrame } );
        pBody->setAngularVelocity( float3{ 0.0f, 1.0f, 0.0f } );
        for ( uint32 frame = 0; frame < 30; ++frame )
        {
            if ( run == 1 )
                pBody->setLocalRotation( float3{ 0.0f, 0.05f * static_cast<float32>( frame + 1u ), 0.0f } );
            if ( run == 2 )
                pBody->setLocalPosition( pBody->getLocalPosition() + float3{ 0.1f, 0.0f, 0.0f } );
            manager.update( GameSeconds{ Internal::kFrame } );
        }
        arrFinalPosition[run] = pBody->getWorldPosition();
        arrFinalYaw[run]      = pBody->getLocalRotation()._y;
    }
    SW_EXPECT_TRUE( arrFinalPosition[0]._y < 49.0f );                          // 반 초 떨어졌다
    SW_EXPECT_NEAR( arrFinalPosition[0]._y, arrFinalPosition[1]._y, 1.0e-3f ); // 회전만 썼다 — 그대로 떨어진다
    SW_EXPECT_TRUE( arrFinalPosition[2]._x > 2.0f );                           // 자리를 썼다
    SW_EXPECT_TRUE( arrFinalYaw[0] > 0.3f );                                   // 반 초 돌았다
    SW_EXPECT_NEAR( arrFinalYaw[0], arrFinalYaw[2], 1.0e-3f );                 // 자리만 썼다 — 그대로 돈다
}

/**
 * @brief [PhysicsCharacterTest] 캐릭터 속도는 실제로 난 속도다 — 서 있으면 0 이고 벽에 막히면 그쪽 몫이 0 이며, 내려 한 속도는 따로 읽는다
 * @details 예전 3D 는 Jolt 에 준 요청을 그대로 돌려줘 서 있어도 중력 한 스텝(0.1635 m/s), 벽에 막혀도 걷는 속도가 남았다(시나리오 localplayers 가 멈춤을 기다리다 졌다).
 */
SW_TEST_CASE( PhysicsCharacterTest, VelocityIsWhatActuallyHappened )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox( manager, "Wall", float3{ 2.0f, 1.0f, 0.0f }, float3{ 0.5f, 1.0f, 2.0f }, PhysicsBodyType::Static ) );
    CharacterControllerComponent* pWalker = Internal::addWalker( manager, "Walker", float3{ 0.0f, 0.05f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pWalker );
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_REQUIRE_TRUE( pWalker->isGrounded() );
    SW_EXPECT_NEAR( 0.0f, pWalker->getVelocity().getLength(), 0.01f );

    pWalker->setMoveVelocity( float3{ 2.0f, 0.0f, 0.0f } );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_NEAR( 2.0f, pWalker->getVelocity()._x, 0.05f );
    for ( uint32 frame = 0; frame < 80; ++frame ) // 벽(x 1.5)까지 걸어 막힌다
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_NEAR( 0.0f, pWalker->getVelocity()._x, 0.05f );
    SW_EXPECT_NEAR( 2.0f, pWalker->getRequestedStepVelocity()._x, 1.0e-4f );
}

/**
 * @brief [PhysicsCharacterTest] 서 있는 캐릭터는 Jolt 이동을 건너뛰어도 상태가 그대로이고, 둘레가 바뀌면 다시 돈다 — 디딘 정적 바닥을 옮기면 떨어지고, 순간이동한 스텝에 바로 움직이고, 새로 놓인 정적 벽 · 깨어 있는 바디가 겹치면 밀어낸다
 * @details 서 있는 캐릭터도 스텝마다 스윕을 돌았다(load/character_move 에서 캐릭터 하나에 20 ~ 24 µs). 건너뛰는 조건(`JoltPhysicsScene::CharacterManager::isResting`)에서
 *          정적 바디 다이제스트 · 자리 대조 · 깨어 있는 바디 찾기 가운데 하나가 빠지면 여기서 진다. 속 바디를 꺼 두어 상자와 닿는 것은 캐릭터 이동뿐이다.
 */
SW_TEST_CASE( PhysicsCharacterTest, RestingCharacterWakesWhenItsSurroundingsChange )
{
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type         = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents  = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                   = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                       = PhysicsBodyType::Static;
    const PhysicsBodyHandle floorBody = pScene->createBody( floor );
    SW_REQUIRE_TRUE( floorBody.isValid() );
    PhysicsCharacterDesc3D desc;
    desc._position                         = float3{ 0.0f, 0.05f, 0.0f };
    desc._bInnerBody                       = false;
    const PhysicsCharacterHandle character = pScene->createCharacter( desc );
    SW_REQUIRE_TRUE( character.isValid() );

    // 수평 요청 없이 아래로만 민다(컨트롤러가 서 있을 때 내는 중력 한 스텝과 같은 꼴).
    const auto stand = [&pScene, character]( uint32 stepCount )
    {
        const PhysicsCharacterMove3D arrMove[] = {
            { character, float3{ 0.0f, -2.0f, 0.0f } }
        };
        for ( uint32 step = 0; step < stepCount; ++step )
        {
            pScene->moveCharacters( arrMove, Internal::kFrame );
            pScene->step( Internal::kFrame );
        }
        PhysicsCharacterState3D state{};
        SW_EXPECT_TRUE( pScene->tryGetCharacterState( character, state ) );
        return state;
    };
    const PhysicsCharacterState3D standing = stand( 30 );
    SW_REQUIRE_TRUE( standing._bGrounded );
    SW_EXPECT_TRUE( standing._groundBody == floorBody );
    const PhysicsCharacterState3D rested = stand( 30 );
    SW_EXPECT_TRUE( rested._bGrounded );
    SW_EXPECT_TRUE( rested._groundBody == floorBody );
    SW_EXPECT_EQUAL( standing._position._x, rested._position._x );
    SW_EXPECT_EQUAL( standing._position._y, rested._position._y );
    SW_EXPECT_EQUAL( standing._position._z, rested._position._z );
    SW_EXPECT_NEAR( 0.0f, rested._velocity.getLength(), 1.0e-6f );

    // 디딘 정적 바닥을 1 m 내리면 따라 떨어진다(바닥 핸들은 그대로 살아 있다).
    pScene->setBodyTransform( floorBody, float3{ 0.0f, -1.5f, 0.0f }, quaternion{} );
    const PhysicsCharacterState3D dropped = stand( 60 );
    SW_EXPECT_TRUE( dropped._bGrounded );
    SW_EXPECT_NEAR( -1.0f, dropped._position._y, 0.05f );

    // 순간이동한 스텝에 바로 움직인다(자리가 달라졌다).
    (void)stand( 30 );
    pScene->setCharacterPosition( character, float3{ 3.0f, 1.0f, 0.0f } );
    const PhysicsCharacterState3D teleported = stand( 1 );
    SW_EXPECT_FALSE( teleported._bGrounded );
    SW_EXPECT_TRUE( teleported._position._y < 1.0f - 0.01f );
    const PhysicsCharacterState3D landed = stand( 90 );
    SW_REQUIRE_TRUE( landed._bGrounded );

    // 쉬는 캐릭터 안에 정적 벽을 새로 놓으면 걷지 않아도 밀려난다(깨어 있는 바디가 아니라 둘레의 정적 바디 다이제스트가 가른다).
    PhysicsBodyDesc3D wall           = floor;
    wall._listShape[0]._halfExtents  = float3{ 0.2f, 0.2f, 0.2f };
    wall._position                   = float3{ landed._position._x - 0.5f * desc._radius - 0.2f, landed._position._y + 0.6f, landed._position._z };
    const PhysicsBodyHandle wallBody = pScene->createBody( wall );
    SW_REQUIRE_TRUE( wallBody.isValid() );
    const PhysicsCharacterState3D walled = stand( 60 );
    SW_EXPECT_TRUE( walled._position._x > landed._position._x + 0.02f );
    pScene->destroyBody( wallBody );
    const PhysicsCharacterState3D beside = stand( 30 );

    // 쉬는 캐릭터에 깨어 있는 상자가 겹치면 캐릭터가 물러나거나 상자를 민다.
    PhysicsBodyDesc3D crate           = floor;
    crate._listShape[0]._halfExtents  = float3{ 0.2f, 0.2f, 0.2f };
    crate._position                   = float3{ beside._position._x + 0.5f * desc._radius + 0.2f, beside._position._y + 0.2f, beside._position._z };
    crate._type                       = PhysicsBodyType::Dynamic;
    crate._mass                       = 1.0f;
    const PhysicsBodyHandle crateBody = pScene->createBody( crate );
    SW_REQUIRE_TRUE( crateBody.isValid() );
    const PhysicsCharacterState3D pushed = stand( 10 );
    float3                        cratePosition{};
    quaternion                    crateRotation{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( crateBody, cratePosition, crateRotation ) );
    SW_EXPECT_TRUE( MathUtil::abs( pushed._position._x - beside._position._x ) + MathUtil::abs( cratePosition._x - crate._position._x ) > 0.02f );
}

/**
 * @brief [PhysicsCharacterTest] 움직이다가 이동 목록에서 빠진 이웃(시간이 멈춘 캐릭터)은 곁의 서 있는 캐릭터를 깨워 두지 않는다
 * @details 예전에는 이웃 사본의 옮김 깃발이 그 이웃의 다음 확정까지 남아 곁의 캐릭터가 스텝마다 Jolt 이동을 돌았다. 결과는 같아 `Physics.Character.rested` 수로만 보인다.
 */
SW_TEST_CASE( PhysicsCharacterTest, StoppedNeighborDoesNotKeepCharacterAwake )
{
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type        = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( floor ).isValid() );
    PhysicsCharacterDesc3D desc;
    desc._position                        = float3{ 0.0f, 0.05f, 0.0f };
    desc._bInnerBody                      = false;
    const PhysicsCharacterHandle standing = pScene->createCharacter( desc );
    desc._position._x                     = 0.9f; // 닿지 않고(반지름 0.3 둘) 둘레 상자는 겹치는 거리
    const PhysicsCharacterHandle neighbor = pScene->createCharacter( desc );
    SW_REQUIRE_TRUE( standing.isValid() && neighbor.isValid() );

    FrameProfilerSubsystem&    profiler   = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
    const uint32               restedSlot = profiler.registerScope( "Physics.Character.rested" );
    FrameProfilerEnableRequest request;
    request.set( profiler, true );
    // 일괄 이동 한 번에서 Jolt 를 건너뛴 캐릭터 수
    const auto countRested = [&pScene, &profiler, restedSlot]( span<const PhysicsCharacterMove3D> listMove )
    {
        profiler.endFrame(); // 앞선 표본을 비운다
        pScene->moveCharacters( listMove, Internal::kFrame );
        pScene->step( Internal::kFrame );
        profiler.endFrame();
        return profiler.getLastFrameCount( restedSlot );
    };

    const PhysicsCharacterMove3D arrBoth[] = {
        {standing, float3{ 0.0f, -2.0f, 0.0f }},
        {neighbor, float3{ 0.0f, -2.0f, 0.0f }}
    };
    for ( uint32 step = 0; step < 30; ++step )
    {
        (void)countRested( arrBoth );
    }
    SW_EXPECT_EQUAL( uint64{ 2 }, countRested( arrBoth ) );
    const PhysicsCharacterMove3D arrWalk[] = {
        { neighbor, float3{ 0.0f, -2.0f, 1.0f } }
    };
    for ( uint32 step = 0; step < 6; ++step )
    {
        (void)countRested( arrWalk );
    }
    const PhysicsCharacterMove3D arrStand[] = {
        { standing, float3{ 0.0f, -2.0f, 0.0f } }
    };
    SW_EXPECT_EQUAL( uint64{ 0 }, countRested( arrStand ) ); // 이웃이 그 뒤에 걸었다 — 한 번은 Jolt 가 돈다
    SW_EXPECT_EQUAL( uint64{ 1 }, countRested( arrStand ) ); // 이웃은 이동 목록에 없다
    request.set( profiler, false );
}

/** @brief [PhysicsCharacterTest] 천장에 머리를 부딪히면 오르던 속도가 끊겨 바로 떨어진다(2D 와 같다). 예전 3D 는 속도가 요청 그대로라 중력이 다 깎을 때까지 천장에 붙어 있었다 */
SW_TEST_CASE( PhysicsCharacterTest, CeilingStopsTheJump )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    CharacterControllerComponent* pWalker = Internal::addWalker( manager, "Jumper", float3{ 0.0f, 0.05f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pWalker );
    const float32 height = 2.0f * ( pWalker->getHalfHeight() + pWalker->getRadius() );
    SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox( manager, "Ceiling", float3{ 0.0f, height + 0.2f + 0.5f, 0.0f }, float3{ 2.0f, 0.5f, 2.0f }, PhysicsBodyType::Static ) ); // 머리 위 0.2 m
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_REQUIRE_TRUE( pWalker->isGrounded() );
    pWalker->jump( 5.0f );
    manager.update( GameSeconds{ Internal::kFrame } );
    SW_REQUIRE_FALSE( pWalker->isGrounded() );
    for ( uint32 frame = 0; frame < 29; ++frame ) // 반 초 — 끊기면 0.3 초 안에 디디고, 붙어 있으면 0.5 초에야 떨어지기 시작한다
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_TRUE( pWalker->isGrounded() );
}

/** @brief [PhysicsCharacterTest] 빈 자리 찾기 — 서 있는 캐릭터의 자리는 비지 않았고, 곁의 빈 자리를 준다. 제 몸은 막는 것으로 보지 않는다 */
SW_TEST_CASE( PhysicsCharacterTest, FreeSpotAvoidsStandingCharacters )
{
    using Internal = PhysicsScene3DTestInternal;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Internal::addFloor( manager ) );
    CharacterControllerComponent* pStanding = Internal::addWalker( manager, "Standing", float3{ 0.0f, 0.0f, 0.0f } );
    CharacterControllerComponent* pNew      = Internal::addWalker( manager, "New", float3{ 5.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pStanding );
    SW_REQUIRE_NOT_NULL( pNew );
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 5; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_TRUE( pStanding->isSpotFree( float3{} ) ); // 제 속 바디
    SW_EXPECT_FALSE( pNew->isSpotFree( float3{} ) );
    const sw::optional<float3> spot = pNew->findFreeSpot( float3{}, 3.0f );
    SW_REQUIRE_TRUE( spot.has_value() );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( *spot, float3{} ) >= 2.0f * pNew->getRadius() );
    SW_EXPECT_FALSE( pNew->findFreeSpot( float3{}, 0.1f ).has_value() ); // 반경 안에 자리가 없다
}

/**
 * @brief [PhysicsScene3DTest] 관절 값 검사 — Jolt 가 Debug 단언으로만 보는 조건(Hinge 한계 범위, Cone 의 수직 단위 축 · 비틀림 · 스윙 범위)을 어기면 짓지 않고 오류를 낸다
 * @details 예전에는 Release 에서 퇴화한 기준 회전(평행한 Cone 축) · 뒤집힌 Hinge 한계로 구속을 지었다.
 */
SW_TEST_CASE( PhysicsScene3DTest, JointDescIsValidatedBeforeJolt )
{
    SW_EXPECT_LOG( "PhysicsScene.JointHingeLimitsInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.JointConeAxesInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.JointConeLimitsInvalid" );
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._position           = float3{ 0.0f, 2.0f, 0.0f };
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsJointDesc3D hinge;
    hinge._bodyA                        = body;
    hinge._anchor                       = float3{ 0.0f, 2.5f, 0.0f };
    hinge._axis                         = float3{ 1.0f, 0.0f, 0.0f };
    hinge._type                         = PhysicsJointType::Hinge;
    hinge._bLimitsEnabled               = true;
    hinge._minLimit                     = -0.5f;
    hinge._maxLimit                     = 0.5f;
    const PhysicsJointHandle validHinge = pScene->createJoint( hinge );
    SW_EXPECT_TRUE( validHinge.isValid() );
    pScene->destroyJoint( validHinge );
    hinge._minLimit = 0.2f; // 아래 한계가 0 보다 크다
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._minLimit = -4.0f; // -π 아래
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._minLimit = 0.0f;
    hinge._maxLimit = 0.0f; // 같은 한계는 Fixed 다
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._maxLimit = 3.12f; // π 안이지만 0.99π 밖 — Jolt 는 받지만 Box2D 는 단언한다(공용 규칙 `isHingeValid`)
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._maxLimit                    = 3.1f; // 0.99π 안
    const PhysicsJointHandle wideHinge = pScene->createJoint( hinge );
    SW_EXPECT_TRUE( wideHinge.isValid() );
    pScene->destroyJoint( wideHinge );
    PhysicsJointDesc2D flatHinge; // 2D 서술자도 같은 함수다
    flatHinge._type           = PhysicsJointType::Hinge;
    flatHinge._bLimitsEnabled = true;
    flatHinge._minLimit       = 0.2f;
    flatHinge._maxLimit       = 0.5f;
    SW_EXPECT_FALSE( flatHinge.validate() );
    flatHinge._minLimit = -0.2f;
    SW_EXPECT_TRUE( flatHinge.validate() );

    PhysicsJointDesc3D cone;
    cone._bodyA                        = body;
    cone._anchor                       = float3{ 0.0f, 2.5f, 0.0f };
    cone._axis                         = float3{ 0.0f, 1.0f, 0.0f };
    cone._normalAxis                   = float3{ 1.0f, 0.0f, 0.0f };
    cone._type                         = PhysicsJointType::Cone;
    cone._minLimit                     = -0.3f;
    cone._maxLimit                     = 0.3f;
    cone._swingLimitNormal             = 0.5f;
    cone._swingLimitPlane              = 0.5f;
    const PhysicsJointHandle validCone = pScene->createJoint( cone );
    SW_EXPECT_TRUE( validCone.isValid() );
    pScene->destroyJoint( validCone );
    cone._normalAxis = float3{ 0.0f, 1.0f, 0.0f }; // 비틀림 축과 평행
    SW_EXPECT_FALSE( pScene->createJoint( cone ).isValid() );
    cone._normalAxis = float3{}; // 축이 없다(부르는 쪽이 평행 성분을 지운 결과)
    SW_EXPECT_FALSE( pScene->createJoint( cone ).isValid() );
    cone._normalAxis = float3{ 1.0f, 0.0f, 0.0f };
    cone._minLimit   = 0.5f; // 아래 > 위
    SW_EXPECT_FALSE( pScene->createJoint( cone ).isValid() );
    cone._minLimit        = -0.3f;
    cone._swingLimitPlane = 4.0f; // π 넘는 스윙
    SW_EXPECT_FALSE( pScene->createJoint( cone ).isValid() );
}

/**
 * @brief [PhysicsScene3DTest] Distance 관절은 Box2D 와 같은 규칙(`PhysicsJointDesc::isDistanceValid`)으로 Jolt 입구에서 거절된다 — 0 길이 · NaN 점 · 아래 > 위 · 음수 한계
 * @details Jolt 는 0 길이를 점 구속으로 받고 음수 한계를 지금 거리로 바꿔 읽어, 같은 값이 백엔드마다 다른 관절이 되었다.
 */
SW_TEST_CASE( PhysicsScene3DTest, DistanceJointUsesSharedRule )
{
    SW_EXPECT_LOG( "PhysicsScene.JointDistanceInvalid" );
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._position           = float3{ 0.0f, 2.0f, 0.0f };
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsJointDesc3D distance;
    distance._bodyA                        = body;
    distance._anchor                       = float3{ 0.0f, 2.0f, 0.0f };
    distance._anchorB                      = float3{ 0.0f, 4.0f, 0.0f };
    distance._type                         = PhysicsJointType::Distance;
    const PhysicsJointHandle validDistance = pScene->createJoint( distance );
    SW_EXPECT_TRUE( validDistance.isValid() );
    pScene->destroyJoint( validDistance );

    distance._anchorB = distance._anchor; // 월드에 이은 Distance 는 두 점이 같다(`JointComponent`)
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
    SW_EXPECT_LOG( "PhysicsScene.JointValuesInvalid" ); // NaN 점은 공용 유한 검사가 Distance 규칙보다 먼저 거절한다
    distance._anchorB = float3{ std::numeric_limits<float32>::quiet_NaN(), 4.0f, 0.0f };
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
    distance._anchorB        = float3{ 0.0f, 4.0f, 0.0f };
    distance._bLimitsEnabled = true;
    distance._minLimit       = 3.0f; // 아래 > 위
    distance._maxLimit       = 1.0f;
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
    distance._minLimit = -1.0f; // 음수는 Jolt 가 지금 거리로 바꿔 읽는다
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
    distance._minLimit                    = 1.0f;
    distance._maxLimit                    = 3.0f;
    const PhysicsJointHandle ropeDistance = pScene->createJoint( distance );
    SW_EXPECT_TRUE( ropeDistance.isValid() );
    pScene->destroyJoint( ropeDistance );

    // 2D 서술자도 같은 함수다.
    PhysicsJointDesc2D flat;
    flat._type    = PhysicsJointType::Distance;
    flat._anchorB = float2{ 0.0f, 1.0f };
    SW_EXPECT_TRUE( flat.validate() );
    flat._anchorB = float2{};
    SW_EXPECT_FALSE( flat.validate() );
}

/**
 * @brief [PhysicsScene3DTest] 무효 핸들로 바디를 지워도 월드에 건 관절은 남고, 이은 바디를 지우면 사라진다
 * @details 월드에 건 관절의 B 도 무효 핸들이다. 관절을 찾을 때 핸들 값만 견주어, 무효 핸들 하나를 지우면 씬의 월드 관절이 모두 사라졌다.
 */
SW_TEST_CASE( PhysicsScene3DTest, DestroyingInvalidBodyKeepsWorldJoints )
{
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._position           = float3{ 0.0f, 2.0f, 0.0f };
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsJointDesc3D distance;
    distance._bodyA                = body;
    distance._anchor               = float3{ 0.0f, 2.0f, 0.0f };
    distance._anchorB              = float3{ 0.0f, 4.0f, 0.0f };
    distance._type                 = PhysicsJointType::Distance;
    const PhysicsJointHandle joint = pScene->createJoint( distance );
    SW_REQUIRE_TRUE( joint.isValid() );
    SW_EXPECT_NEAR( pScene->getJointPosition( joint ), 2.0f, 1.0e-4f );

    pScene->destroyBody( PhysicsBodyHandle{} );
    SW_EXPECT_TRUE( pScene->isJointValid( joint ) );
    pScene->destroyBody( body );
    SW_EXPECT_FALSE( pScene->isJointValid( joint ) );
}

/**
 * @brief [PhysicsScene3DTest] Slider 관절은 Box2D 와 같은 규칙(`PhysicsJointDesc::isSliderValid`)으로 Jolt 입구에서 거절된다 — 0 축 · 지을 때의 자리(0)를 품지 않는 한계 · 같은 한계 · NaN
 * @details Jolt 는 0 축을 Y 축으로 바꿔 지었고(`NormalizedOr`), 0 을 품지 않는 한계는 Debug 단언으로만 봤다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SliderJointUsesSharedRule )
{
    SW_EXPECT_LOG( "PhysicsScene.JointSliderInvalid" );
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._position           = float3{ 0.0f, 2.0f, 0.0f };
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsJointDesc3D slider;
    slider._bodyA                        = body;
    slider._anchor                       = float3{ 0.0f, 2.0f, 0.0f };
    slider._axis                         = float3{ 1.0f, 0.0f, 0.0f };
    slider._type                         = PhysicsJointType::Slider;
    slider._bLimitsEnabled               = true;
    slider._minLimit                     = -1.0f;
    slider._maxLimit                     = 1.0f;
    const PhysicsJointHandle validSlider = pScene->createJoint( slider );
    SW_EXPECT_TRUE( validSlider.isValid() );
    pScene->destroyJoint( validSlider );

    slider._axis = float3{}; // 이동축이 없다
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._axis     = float3{ 1.0f, 0.0f, 0.0f };
    slider._minLimit = 0.5f; // 지을 때의 자리(0)가 한계 밖
    slider._maxLimit = 1.5f;
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._minLimit = 0.0f; // 같은 한계는 Fixed 다
    slider._maxLimit = 0.0f;
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._maxLimit = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._bLimitsEnabled              = false; // 끈 한계는 보지 않는다
    const PhysicsJointHandle freeSlider = pScene->createJoint( slider );
    SW_EXPECT_TRUE( freeSlider.isValid() );
    pScene->destroyJoint( freeSlider );

    // 2D 서술자도 같은 함수다.
    PhysicsJointDesc2D flat;
    flat._type           = PhysicsJointType::Slider;
    flat._axis           = float2{ 0.0f, 1.0f };
    flat._bLimitsEnabled = true;
    flat._minLimit       = 0.0f;
    flat._maxLimit       = 2.0f;
    SW_EXPECT_TRUE( flat.validate() );
    flat._minLimit = 0.1f;
    SW_EXPECT_FALSE( flat.validate() );
}

/**
 * @brief [PhysicsScene3DTest] 뜬 시뮬레이션 상태를 다른 실행처럼 지은 새 씬(다른 차례 · 다른 오브젝트 id)에 되돌리면 다음 300 스텝의 자리와 접촉 이벤트가 기록과 같다
 * @details 상자가 쌓여 닿은 뒤에 뜬다. 접촉 캐시(웜스타트)가 빠지면 첫 스텝의 충격량이 달라 자리가 갈리고, 접촉 추적기의 쌍이 빠지면 이어지는 접촉의 유지가
 *          나오지 않거나 시작이 다시 나온다. 한 스레드 스텝과 잡 스텝 둘 다 본다. 리플레이 키(`ScenePhysicsSubsystem::writeSimulationState`)의 바탕이다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateReplaysNextStepsExactly )
{
    using Internal                              = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system    = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pRecorded = system.createScene3D();
    SW_REQUIRE_TRUE( pRecorded != nullptr );
    vector<PhysicsBodyHandle> listRecordedBox;
    SW_REQUIRE_TRUE( Internal::createStack( *pRecorded, false, listRecordedBox ) );
    vector<float3>               listBeforeSave;
    vector<Internal::ContactKey> listContactBeforeSave;
    Internal::stepAndRecord( *pRecorded, listRecordedBox, false, 30, listBeforeSave, listContactBeforeSave );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pRecorded->saveSimulationState( state ) );
    vector<float3>               listExpected;
    vector<Internal::ContactKey> listExpectedContact;
    Internal::stepAndRecord( *pRecorded, listRecordedBox, false, 300, listExpected, listExpectedContact );
    SW_REQUIRE_TRUE( listExpectedContact.empty() == false ); // 닿은 쌍의 유지가 나와야 쌍을 잃은 것을 가려낸다
    SW_EXPECT_TRUE( listExpectedContact.front()._phase != PhysicsContactPhase::Begin );

    // 0 은 늘 잡 시스템(워커)으로, 큰 값은 늘 호출 스레드로 스텝한다. 기록은 기본값(작은 씬이라 한 스레드)이다.
    for ( const uint32 serialStepMaxActiveBodies : { 0u, 1000000u } )
    {
        PhysicsSettings settings                  = system.getSettings();
        settings._serialStepMaxActiveBodies       = serialStepMaxActiveBodies;
        const unique_ptr<IPhysicsScene3D> pReplay = PhysicsBackend::createScene3D( settings );
        SW_REQUIRE_TRUE( pReplay != nullptr );
        vector<PhysicsBodyHandle> listReplayBox;
        SW_REQUIRE_TRUE( Internal::createStack( *pReplay, true, listReplayBox ) );
        SW_REQUIRE_TRUE( pReplay->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeStackUserDataMap( true ) ) );
        vector<float3>               listActual;
        vector<Internal::ContactKey> listActualContact;
        Internal::stepAndRecord( *pReplay, listReplayBox, true, 300, listActual, listActualContact );
        SW_REQUIRE_TRUE( listActual.size() == listExpected.size() );
        SW_EXPECT_EQUAL( Internal::countDiffering( listActual, listExpected ), 0u );
        SW_EXPECT_TRUE( listActualContact == listExpectedContact );
    }
}

/**
 * @brief [PhysicsScene3DTest] 뜬 상태가 쥔 바디가 씬에서 빠졌으면 같은 안정 열쇠로 다시 지을 수 없어 오류를 남기고 거절한다
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateRefusesDifferentBodies )
{
    SW_EXPECT_LOG( "PhysicsScene.SimulationStateBodyCount" );
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pSaved = system.createScene3D();
    SW_REQUIRE_TRUE( pSaved != nullptr );
    vector<PhysicsBodyHandle> listBox;
    SW_REQUIRE_TRUE( Internal::createStack( *pSaved, false, listBox ) );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pSaved->saveSimulationState( state ) );
    pSaved->destroyBody( listBox[0] );
    SW_EXPECT_FALSE( pSaved->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeStackUserDataMap( false ) ) );
}

/**
 * @brief [PhysicsScene3DTest] 끝(Jolt 바이트)이 잘린 상태는 거절하고 씬을 부르기 전 그대로 둔다. 다음 스텝들이 되돌리기를 부르지 않은 씬과 비트까지 같다
 * @details Jolt 바이트는 되돌려 보아야 깨진 것을 안다. 반쯤 되돌린 바디나 비운 접촉 쌍을 남기면 거절한 뒤의 재생이 갈린다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateRefusedRestoreKeepsTheScene )
{
    SW_EXPECT_LOG( "PhysicsScene.SimulationStateNotRestored" );
    using Internal                      = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&      system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    vector<float3>               listExpected;
    vector<float3>               listActual;
    vector<Internal::ContactKey> listExpectedContact;
    vector<Internal::ContactKey> listActualContact;
    for ( const bool bRestore : { false, true } )
    {
        const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
        SW_REQUIRE_TRUE( pScene != nullptr );
        vector<PhysicsBodyHandle> listBox;
        SW_REQUIRE_TRUE( Internal::createStack( *pScene, false, listBox ) );
        vector<float3>               listIgnored;
        vector<Internal::ContactKey> listIgnoredContact;
        Internal::stepAndRecord( *pScene, listBox, false, 10, listIgnored, listIgnoredContact );
        vector<uint8> state;
        SW_REQUIRE_TRUE( pScene->saveSimulationState( state ) );
        Internal::stepAndRecord( *pScene, listBox, false, 30, listIgnored, listIgnoredContact );
        if ( bRestore )
        {
            state.resize( state.size() - 8 );
            SW_EXPECT_FALSE( pScene->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeStackUserDataMap( false ) ) );
        }
        Internal::stepAndRecord( *pScene, listBox, false, 60, bRestore ? listActual : listExpected, bRestore ? listActualContact : listExpectedContact );
    }
    SW_REQUIRE_TRUE( listActual.size() == listExpected.size() );
    SW_EXPECT_EQUAL( Internal::countDiffering( listActual, listExpected ), 0u );
    SW_EXPECT_TRUE( listActualContact == listExpectedContact );
}

/**
 * @brief [PhysicsScene3DTest] 바퀴가 상태의 바퀴 자세 칸(`kPhysicsMaxWheelPoseCount`)보다 많은 차와, 이미 차가 붙은 차체에 붙이는 둘째 차는 짓지 않는다
 * @details 다섯째 바퀴부터는 상태에서 자세가 조용히 빠졌고, 한 차체의 두 차는 두 서스펜션이 같은 바디를 끌었다.
 */
SW_TEST_CASE( PhysicsScene3DTest, WheeledVehicleRefusesExtraWheelsAndSecondVehicle )
{
    SW_EXPECT_LOG( "PhysicsScene.WheeledVehicleTooManyWheels" );
    SW_EXPECT_LOG( "PhysicsScene.WheeledVehicleChassisTaken" );
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_TRUE( pScene != nullptr );
    PhysicsBodyDesc3D chassis;
    chassis._listShape.push_back( PhysicsShapeDesc3D{} );
    chassis._listShape[0]._type        = PhysicsShapeType3D::Box;
    chassis._listShape[0]._halfExtents = float3{ 1.0f, 0.5f, 2.0f };
    chassis._position                  = float3{ 0.0f, 2.0f, 0.0f };
    chassis._type                      = PhysicsBodyType::Dynamic;
    const PhysicsBodyHandle body       = pScene->createBody( chassis );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsWheeledVehicleDesc vehicle;
    for ( const float3& position : {
              float3{-1.0f, 0.0f,  1.5f},
              float3{ 1.0f, 0.0f,  1.5f},
              float3{-1.0f, 0.0f, -1.5f},
              float3{ 1.0f, 0.0f, -1.5f}
    } )
    {
        PhysicsWheeledVehicleDesc::WheelDesc wheel;
        wheel._position = position;
        vehicle._listWheel.push_back( wheel );
    }
    vehicle._listDrivenAxle                 = { 0, 1 };
    PhysicsWheeledVehicleDesc tooManyWheels = vehicle;
    tooManyWheels._listWheel.resize( kPhysicsMaxWheelPoseCount + 1, vehicle._listWheel[2] );
    SW_EXPECT_FALSE( pScene->createWheeledVehicle( body, tooManyWheels ).isValid() );
    SW_EXPECT_LOG( "PhysicsScene.WheeledVehicleValuesInvalid" );
    PhysicsWheeledVehicleDesc negativeRadius = vehicle;
    negativeRadius._listWheel[0]._radius     = -0.35f;
    SW_EXPECT_FALSE( pScene->createWheeledVehicle( body, negativeRadius ).isValid() );

    const PhysicsVehicleHandle first = pScene->createWheeledVehicle( body, vehicle );
    SW_REQUIRE_TRUE( first.isValid() );
    SW_EXPECT_FALSE( pScene->createWheeledVehicle( body, vehicle ).isValid() );
    PhysicsVehicleState state;
    SW_REQUIRE_TRUE( pScene->tryGetVehicleState( first, state ) );
    SW_EXPECT_EQUAL( state._wheelCount, 4u );

    // 구동 차축이 없는 차(트레일러)와 외바퀴 차축 둘(이륜차)도 만든다. 차체 하나에 차 하나라 앞의 것을 지우고 잇는다.
    pScene->destroyVehicle( first );
    PhysicsWheeledVehicleDesc trailer = vehicle;
    trailer._listDrivenAxle.clear();
    const PhysicsVehicleHandle trailerVehicle = pScene->createWheeledVehicle( body, trailer );
    SW_REQUIRE_TRUE( trailerVehicle.isValid() );
    pScene->step( PhysicsScene3DTestInternal::kFrame );
    pScene->destroyVehicle( trailerVehicle );

    PhysicsWheeledVehicleDesc            motorcycle;
    PhysicsWheeledVehicleDesc::WheelDesc wheel;
    wheel._position = float3{ 0.0f, 0.0f, 0.8f };
    motorcycle._listWheel.push_back( wheel );
    wheel._position = float3{ 0.0f, 0.0f, -0.8f };
    motorcycle._listWheel.push_back( wheel );
    motorcycle._listDrivenAxle                   = { 1, kPhysicsNoWheel };
    motorcycle._maxLeanAngle                     = 0.7f;
    const PhysicsVehicleHandle motorcycleVehicle = pScene->createWheeledVehicle( body, motorcycle );
    SW_REQUIRE_TRUE( motorcycleVehicle.isValid() );
    pScene->step( PhysicsScene3DTestInternal::kFrame );
    SW_REQUIRE_TRUE( pScene->tryGetVehicleState( motorcycleVehicle, state ) );
    SW_EXPECT_EQUAL( state._wheelCount, 2u );
}

/**
 * @brief [PhysicsScene3DTest] 뜬 뒤에 선 바디(키를 찍은 프레임에 아직 짓지 않은 래그돌 자리)는 짝 없이 남고, 뜬 바디는 다음 300 스텝이 기록과 같다
 * @details 다시 지은 씬에서 관절이 걸린 새 바디를 먼저 지어 뜬 바닥의 Jolt 번호를 쥐게 한다. 되돌리기는 그 바디를 관절과 함께 새 번호로 옮긴 뒤 뜬 바디를 제 번호로 다시 짓는다.
 *          리플레이 킬캠의 첫 키 복원이 `PhysicsScene.SimulationStateBodyCount` 로 거절되던 자리다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateKeepsBodiesBuiltAfterSave )
{
    using Internal                              = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system    = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pRecorded = system.createScene3D();
    SW_REQUIRE_TRUE( pRecorded != nullptr );
    vector<PhysicsBodyHandle> listRecordedBox;
    SW_REQUIRE_TRUE( Internal::createStack( *pRecorded, false, listRecordedBox ) );
    vector<float3>               listBeforeSave;
    vector<Internal::ContactKey> listContactBeforeSave;
    Internal::stepAndRecord( *pRecorded, listRecordedBox, false, 30, listBeforeSave, listContactBeforeSave );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pRecorded->saveSimulationState( state ) );
    vector<float3>               listExpected;
    vector<Internal::ContactKey> listExpectedContact;
    Internal::stepAndRecord( *pRecorded, listRecordedBox, false, 300, listExpected, listExpectedContact );

    const unique_ptr<IPhysicsScene3D> pReplay = system.createScene3D();
    SW_REQUIRE_TRUE( pReplay != nullptr );
    // 바닥에서 먼 진자 하나(월드에 경첩으로 매단 동적 바디). 먼저 지어 뜬 씬의 첫 Jolt 번호를 쥔다.
    PhysicsBodyDesc3D hingeBodyDesc;
    hingeBodyDesc._listShape.push_back( PhysicsShapeDesc3D{} );
    hingeBodyDesc._listShape[0]._type        = PhysicsShapeType3D::Box;
    hingeBodyDesc._listShape[0]._halfExtents = float3{ 0.2f, 0.4f, 0.2f };
    hingeBodyDesc._position                  = float3{ 60.5f, 10.0f, 0.0f };
    hingeBodyDesc._type                      = PhysicsBodyType::Dynamic;
    hingeBodyDesc._mass                      = 1.0f;
    hingeBodyDesc._userData                  = 5000; // 다른 실행의 사용자 값(`kOtherRunID - 처음 값`, 상자 1 이 999)과 겹치지 않는 값
    const PhysicsBodyHandle hingeBody        = pReplay->createBody( hingeBodyDesc );
    SW_REQUIRE_TRUE( hingeBody.isValid() );
    PhysicsJointDesc3D hinge;
    hinge._bodyA                        = hingeBody;
    hinge._anchor                       = float3{ 60.0f, 11.0f, 0.0f };
    hinge._axis                         = float3{ 0.0f, 0.0f, 1.0f };
    hinge._type                         = PhysicsJointType::Hinge;
    const PhysicsJointHandle hingeJoint = pReplay->createJoint( hinge );
    SW_REQUIRE_TRUE( hingeJoint.isValid() );
    vector<PhysicsBodyHandle> listReplayBox;
    SW_REQUIRE_TRUE( Internal::createStack( *pReplay, true, listReplayBox ) );
    SW_REQUIRE_TRUE( pReplay->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeStackUserDataMap( true ) ) );
    SW_EXPECT_TRUE( pReplay->isBodyValid( hingeBody ) );
    SW_EXPECT_TRUE( pReplay->isJointValid( hingeJoint ) );

    vector<float3>               listActual;
    vector<Internal::ContactKey> listActualContact;
    Internal::stepAndRecord( *pReplay, listReplayBox, true, 300, listActual, listActualContact );
    SW_REQUIRE_TRUE( listActual.size() == listExpected.size() );
    SW_EXPECT_EQUAL( Internal::countDiffering( listActual, listExpected ), 0u );
    SW_EXPECT_TRUE( listActualContact == listExpectedContact );
    // 옮긴 진자는 관절에 매달린 채 흔들린다(관절이 옛 바디를 가리키면 떨어진다).
    float3     hingeBodyPosition{};
    quaternion hingeBodyRotation{};
    SW_REQUIRE_TRUE( pReplay->tryGetBodyTransform( hingeBody, hingeBodyPosition, hingeBodyRotation ) );
    SW_EXPECT_TRUE( ( hingeBodyPosition - hinge._anchor ).getLengthSquared() < 4.0f );
}

/** @brief [PhysicsScene3DTest] 뜰 때의 사용자 값이 옮김 표에 없으면(씬 스냅숏이 되살리지 않은 오브젝트) 오류를 남기고 거절한다. 옛 값을 그대로 쓰면 남의 바디와 짝지을 수 있다 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateRefusesUnmappedUserData )
{
    SW_EXPECT_LOG( "PhysicsScene.SimulationStateUserDataUnmapped" );
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pSaved = system.createScene3D();
    SW_REQUIRE_TRUE( pSaved != nullptr );
    vector<PhysicsBodyHandle> listBox;
    SW_REQUIRE_TRUE( Internal::createStack( *pSaved, false, listBox ) );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pSaved->saveSimulationState( state ) );
    unordered_map<uint64, uint64> mapUserData = Internal::makeStackUserDataMap( false );
    mapUserData.erase( Internal::kFloorID );
    SW_EXPECT_FALSE( pSaved->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, mapUserData ) );
}

/**
 * @brief [PhysicsScene3DTest] 무너진 상자 더미를 200 스텝 돌려 일부가 잠든 뒤 뜨고, 같은 차례로 새로 지은 씬에 되돌리면 다음 100 스텝의 자리 · 회전이 비트까지 같다
 * @details `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes/Jolt` 가 틱 200 키로 되돌린 뒤 첫 스텝에서 갈렸다. 이 케이스는 컴포넌트 · 씬 스냅숏 없이 Jolt 씬만으로
 *          같은 더미를 되돌린다. 여기서도 갈리면 잠든 바디나 큰 섬의 상태가 키에서 빠진 것이고, 같으면 갈림은 씬 길(컴포넌트 · 자세 칸)에 있다.
 *          새 씬은 모든 바디를 깨운 채 지으므로 Jolt 의 깨어 있는 바디 목록 차례가 뜬 씬과 다르다(되돌리기가 잠든 바디를 목록에서 뺀다).
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateWithSleepingBodiesReplaysExactly )
{
    using Internal                              = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system    = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pRecorded = system.createScene3D();
    SW_REQUIRE_TRUE( pRecorded != nullptr );
    vector<PhysicsBodyHandle> listRecordedCrate;
    SW_REQUIRE_TRUE( Internal::createPile( *pRecorded, listRecordedCrate ) );
    vector<float32> listBeforeSave;
    Internal::stepAndRecord( *pRecorded, listRecordedCrate, 200, listBeforeSave );
    uint32 sleepingCount = 0;
    for ( const PhysicsBodyHandle crate : listRecordedCrate )
    {
        sleepingCount += pRecorded->isBodySleeping( crate ) ? 1u : 0u;
    }
    SW_EXPECT_TRUE( 0 < sleepingCount && sleepingCount < listRecordedCrate.size() ); // 잠든 바디와 깨어 있는 바디가 섞여 있어야 이 케이스가 본다
    vector<uint8> state;
    SW_REQUIRE_TRUE( pRecorded->saveSimulationState( state ) );
    vector<float32> listExpected;
    Internal::stepAndRecord( *pRecorded, listRecordedCrate, 100, listExpected );

    const unique_ptr<IPhysicsScene3D> pReplay = system.createScene3D();
    SW_REQUIRE_TRUE( pReplay != nullptr );
    vector<PhysicsBodyHandle> listReplayCrate;
    SW_REQUIRE_TRUE( Internal::createPile( *pReplay, listReplayCrate ) );
    SW_REQUIRE_TRUE( pReplay->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makePileUserDataMap() ) );
    vector<float32> listActual;
    Internal::stepAndRecord( *pReplay, listReplayCrate, 100, listActual );
    SW_REQUIRE_TRUE( listActual.size() == listExpected.size() );
    size_t firstDiffering = listActual.size();
    for ( size_t index = 0; index < listActual.size() && firstDiffering == listActual.size(); ++index )
    {
        firstDiffering = listActual[index] == listExpected[index] ? listActual.size() : index;
    }
    SW_EXPECT_EQUAL( listActual.size(), firstDiffering ); // 다르면 첫 칸 ÷ (상자 수 × 7) 이 갈린 스텝이다
}

/**
 * @brief [PhysicsScene3DTest] 관절 · 캐릭터가 있는 씬도 뜬 상태를 다른 실행처럼 지은 씬(관절을 거꾸로 짓고 오브젝트 id 가 다르다)에 되돌리면 다음 300 스텝이 비트까지 같다
 * @details 사슬은 비스듬히 매달려 흔들리고, 캐릭터가 걸어와 아래 고리를 민다. 관절의 누적 충격량(웜스타트)이 빠지거나 Jolt 의 구속 차례로 짝지으면 첫 스텝부터 고리 자리가 갈리고,
 *          캐릭터 상태(디딤 · 접촉)가 빠지면 캐릭터 자리가 갈린다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateWithJointsAndCharacterReplaysExactly )
{
    using Internal                              = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system    = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pRecorded = system.createScene3D();
    SW_REQUIRE_TRUE( pRecorded != nullptr );
    vector<PhysicsBodyHandle> listRecordedLink;
    PhysicsCharacterHandle    recordedCharacter{};
    SW_REQUIRE_TRUE( Internal::createChain( *pRecorded, false, listRecordedLink, recordedCharacter ) );
    vector<float3> listBeforeSave;
    Internal::walkAndRecord( *pRecorded, listRecordedLink, recordedCharacter, 30, listBeforeSave );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pRecorded->saveSimulationState( state ) );
    vector<float3> listExpected;
    Internal::walkAndRecord( *pRecorded, listRecordedLink, recordedCharacter, 300, listExpected );

    const unique_ptr<IPhysicsScene3D> pReplay = system.createScene3D();
    SW_REQUIRE_TRUE( pReplay != nullptr );
    vector<PhysicsBodyHandle> listReplayLink;
    PhysicsCharacterHandle    replayCharacter{};
    SW_REQUIRE_TRUE( Internal::createChain( *pReplay, true, listReplayLink, replayCharacter ) );
    SW_REQUIRE_TRUE( pReplay->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeChainUserDataMap( true ) ) );
    vector<float3> listActual;
    Internal::walkAndRecord( *pReplay, listReplayLink, replayCharacter, 300, listActual );
    SW_REQUIRE_TRUE( listActual.size() == listExpected.size() );
    SW_EXPECT_EQUAL( PhysicsScene3DTestInternal::countDiffering( listActual, listExpected ), 0u );
}

/** @brief [PhysicsScene3DTest] 관절 수가 뜰 때와 다르면 되돌리기는 오류를 남기고 거절한다(구속 상태를 엇갈린 관절에 얹지 않는다) */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateRefusesDifferentJoints )
{
    SW_EXPECT_LOG( "PhysicsScene.SimulationStateConstraintCount" );
    using Internal                           = PhysicsScene3DTestInternal;
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pSaved = system.createScene3D();
    SW_REQUIRE_TRUE( pSaved != nullptr );
    vector<PhysicsBodyHandle> listLink;
    PhysicsCharacterHandle    character{};
    SW_REQUIRE_TRUE( Internal::createChain( *pSaved, false, listLink, character ) );
    vector<uint8> state;
    SW_REQUIRE_TRUE( pSaved->saveSimulationState( state ) );
    PhysicsJointDesc3D extra;
    extra._bodyA  = listLink[2];
    extra._anchor = float3{ 0.9f, 1.0f, 0.0f };
    extra._type   = PhysicsJointType::Fixed;
    SW_REQUIRE_TRUE( pSaved->createJoint( extra ).isValid() );
    SW_EXPECT_FALSE( pSaved->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeChainUserDataMap( false ) ) );
}

/**
 * @brief [PhysicsScene3DTest] 뜬 상태를 같은 씬에 되돌린 뒤 다시 뜨면 바이트가 같다(쌓인 상자의 바디 짝 표 · 접촉 쌍, 사슬의 구속 · 캐릭터 칸)
 * @details 상태 값 형식(`JoltPhysicsScene::SimulationState`)의 쓰기와 읽기가 칸을 빠뜨리거나 어긋나게 놓으면 두 번째 바이트가 달라진다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SimulationStateRoundTripsToSameBytes )
{
    const PhysicsSubsystem& system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    {
        using Internal                           = PhysicsScene3DTestInternal;
        const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
        SW_REQUIRE_TRUE( pScene != nullptr );
        vector<PhysicsBodyHandle> listBox;
        SW_REQUIRE_TRUE( Internal::createStack( *pScene, false, listBox ) );
        vector<float3>               listIgnored;
        vector<Internal::ContactKey> listContact;
        Internal::stepAndRecord( *pScene, listBox, false, 30, listIgnored, listContact );
        SW_REQUIRE_TRUE( listContact.empty() == false ); // 닿은 쌍이 있어야 접촉 쌍 칸을 본다
        vector<uint8> state;
        SW_REQUIRE_TRUE( pScene->saveSimulationState( state ) );
        SW_REQUIRE_TRUE( pScene->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeStackUserDataMap( false ) ) );
        vector<uint8> stateAgain;
        SW_REQUIRE_TRUE( pScene->saveSimulationState( stateAgain ) );
        SW_EXPECT_TRUE( stateAgain == state );
    }
    {
        using Internal                           = PhysicsScene3DTestInternal;
        const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
        SW_REQUIRE_TRUE( pScene != nullptr );
        vector<PhysicsBodyHandle> listLink;
        PhysicsCharacterHandle    character{};
        SW_REQUIRE_TRUE( Internal::createChain( *pScene, false, listLink, character ) );
        vector<float3> listIgnored;
        Internal::walkAndRecord( *pScene, listLink, character, 30, listIgnored );
        vector<uint8> state;
        SW_REQUIRE_TRUE( pScene->saveSimulationState( state ) );
        SW_REQUIRE_TRUE( pScene->restoreSimulationState( span<const uint8>{ state.data(), state.size() }, Internal::makeChainUserDataMap( false ) ) );
        vector<uint8> stateAgain;
        SW_REQUIRE_TRUE( pScene->saveSimulationState( stateAgain ) );
        SW_EXPECT_TRUE( stateAgain == state );
    }
}

/**
 * @brief [PhysicsScene3DTest] 짐이 하나인 도르래(윈치)는 관절의 새 힙 블록에 NaN 비트가 남아 있어도 짐을 매달아 둔다
 * @details Jolt 5.7.0 `PulleyConstraint` 는 정적 바디 쪽 야코비안 칸을 채우지 않고 읽는다(`JoltPhysicsScene.cpp` 의 `findSingleLoadRope`). 그 구속으로 되돌리면 자리가 NaN 이 된다.
 *          배포본은 할당 관찰자가 없어 블록을 채우지 않는다.
 */
SW_TEST_CASE( PhysicsScene3DTest, SingleLoadPulleySurvivesNaNHeap )
{
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D box;
    box._listShape.push_back( PhysicsShapeDesc3D{} );
    box._listShape[0]._type        = PhysicsShapeType3D::Box;
    box._listShape[0]._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    box._type                      = PhysicsBodyType::Dynamic;
    box._mass                      = 10.0f;
    const PhysicsBodyHandle load   = pScene->createBody( box );
    SW_REQUIRE_TRUE( load.isValid() );

    PhysicsJointDesc3D rope;
    rope._type    = PhysicsJointType::Pulley;
    rope._bodyA   = load;
    rope._anchor  = float3{ 0.0f, 0.5f, 0.0f };
    rope._anchorB = rope._fixedPointA = rope._fixedPointB = float3{ 0.0f, 4.0f, 0.0f };

    Subscription fill              = Memory::registerAllocationListener( &kNaNFillListener );
    t_filledBlockCount             = 0;
    t_bFillNewBlocks               = true;
    const PhysicsJointHandle joint = pScene->createJoint( rope );
    t_bFillNewBlocks               = false;
    fill.reset();
    SW_REQUIRE_TRUE( joint.isValid() );
    SW_EXPECT_TRUE( build::kShipping || t_filledBlockCount > 0 );

    for ( uint32 step = 0; step < 120; ++step )
    {
        pScene->step( PhysicsScene3DTestInternal::kFrame );
    }
    float3     position{};
    quaternion rotation{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( load, position, rotation ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( position._y ) );
    SW_EXPECT_NEAR( 0.0f, position._y, 0.25f ); // 로프가 없으면 2 초에 약 20 m 떨어진다
}

/**
 * @brief [PhysicsScene3DTest] 정적 바디를 자는 바디 안으로 옮기면 깨운다 — 옛 자리만 깨우면 묻힌 채 잔다
 */
SW_TEST_CASE( PhysicsScene3DTest, StaticBodyMovedIntoASleepingBodyWakesIt )
{
    const PhysicsSubsystem&           system = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsBodyDesc3D floor;
    floor._listShape.push_back( PhysicsShapeDesc3D{} );
    floor._listShape[0]._type        = PhysicsShapeType3D::Box;
    floor._listShape[0]._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    floor._position                  = float3{ 0.0f, -0.5f, 0.0f };
    floor._type                      = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( floor ).isValid() );
    PhysicsBodyDesc3D crate           = floor;
    crate._listShape[0]._halfExtents  = float3{ 0.2f, 0.2f, 0.2f };
    crate._position                   = float3{ 0.0f, 0.2f, 0.0f };
    crate._type                       = PhysicsBodyType::Dynamic;
    PhysicsBodyDesc3D wall            = crate;
    wall._position                    = float3{ 5.0f, 0.2f, 0.0f };
    wall._type                        = PhysicsBodyType::Static;
    const PhysicsBodyHandle crateBody = pScene->createBody( crate );
    const PhysicsBodyHandle wallBody  = pScene->createBody( wall );
    SW_REQUIRE_TRUE( crateBody.isValid() && wallBody.isValid() );
    for ( uint32 step = 0; step < 600 && pScene->isBodySleeping( crateBody ) == false; ++step )
    {
        pScene->step( PhysicsScene3DTestInternal::kFrame );
    }
    SW_REQUIRE_TRUE( pScene->isBodySleeping( crateBody ) );

    pScene->setBodyTransform( wallBody, float3{ 0.3f, 0.2f, 0.0f }, quaternion{} ); // 상자에 0.1 m 겹친다
    SW_EXPECT_FALSE( pScene->isBodySleeping( crateBody ) );
}

/**
 * @brief [PhysicsScene3DTest] 값이 같은 볼록 껍질 바디는 셰이프를 나눠 써도 혼자 만든 것과 같고, 값이 다른 바디 · 셰이프를 바꾼 바디는 남의 셰이프를 쓰지 않는다
 * @details 변이: `PhysicsShapeDesc3D::isBitwiseEqual` 이 점을 보지 않으면 큰 상자 껍질이 작은 것의 셰이프를 받아 거리 단언이 진다.
 */
SW_TEST_CASE( PhysicsScene3DTest, BodiesSharingCookedShapesKeepTheirOwnGeometry )
{
    const unique_ptr<IPhysicsScene3D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const auto makeHull = []( float32 half, float32 x )
    {
        PhysicsShapeDesc3D shape;
        shape._type = PhysicsShapeType3D::ConvexHull;
        for ( uint32 corner = 0; corner < 8; ++corner )
        {
            shape._listPoint.push_back( float3{ ( corner & 1u ) != 0 ? half : -half, ( corner & 2u ) != 0 ? half : -half, ( corner & 4u ) != 0 ? half : -half } );
        }
        PhysicsBodyDesc3D desc;
        desc._listShape.push_back( shape );
        desc._position = float3{ x, 0.0f, 0.0f };
        desc._type     = PhysicsBodyType::Static;
        return desc;
    };
    const auto measureTop = [&pScene]( float32 x )
    {
        PhysicsCastHit3D hit;
        const bool       bHit = pScene->raycast( float3{ x, 5.0f, 0.0f }, float3{ 0.0f, -1.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit );
        return bHit ? hit._distance : -1.0f;
    };

    const PhysicsBodyHandle first  = pScene->createBody( makeHull( 0.5f, 0.0f ) );
    const PhysicsBodyHandle second = pScene->createBody( makeHull( 0.5f, 10.0f ) );
    const PhysicsBodyHandle bigger = pScene->createBody( makeHull( 1.0f, 20.0f ) );
    SW_REQUIRE_TRUE( first.isValid() && second.isValid() && bigger.isValid() );
    SW_EXPECT_NEAR( 4.5f, measureTop( 0.0f ), 0.06f );
    SW_EXPECT_NEAR( 4.5f, measureTop( 10.0f ), 0.06f );
    SW_EXPECT_NEAR( 4.0f, measureTop( 20.0f ), 0.06f );

    pScene->destroyBody( first );
    SW_EXPECT_NEAR( 4.5f, measureTop( 10.0f ), 0.06f );
    SW_REQUIRE_TRUE( pScene->setBodyShape( second, makeHull( 1.0f, 0.0f )._listShape, hashed_string{}, 0.0f ) );
    SW_EXPECT_NEAR( 4.0f, measureTop( 10.0f ), 0.06f );
    pScene->destroyBody( bigger );
    SW_EXPECT_NEAR( 4.0f, measureTop( 10.0f ), 0.06f );
    SW_REQUIRE_TRUE( pScene->setBodyShape( second, makeHull( 0.5f, 0.0f )._listShape, hashed_string{}, 0.0f ) );
    SW_EXPECT_NEAR( 4.5f, measureTop( 10.0f ), 0.06f );

    // 미리 만든 셰이프로 바꾼 바디는 핸들을 지운 뒤에도 그 셰이프이고, 낡은 핸들은 거절되며 바디를 바꾸지 않는다.
    const PhysicsShapeHandle prepared = pScene->createShape( makeHull( 1.0f, 0.0f )._listShape, hashed_string{} );
    SW_REQUIRE_TRUE( prepared.isValid() );
    SW_EXPECT_NEAR( 4.5f, measureTop( 10.0f ), 0.06f ); // 만들기만 해서는 바뀌지 않는다
    SW_REQUIRE_TRUE( pScene->setBodySharedShape( second, prepared, hashed_string{}, 0.0f ) );
    pScene->destroyShape( prepared );
    SW_EXPECT_NEAR( 4.0f, measureTop( 10.0f ), 0.06f );
    SW_EXPECT_LOG( "PhysicsScene.SetBodySharedShapeStaleHandle" );
    SW_EXPECT_FALSE( pScene->setBodySharedShape( second, prepared, hashed_string{}, 0.0f ) );
    SW_EXPECT_NEAR( 4.0f, measureTop( 10.0f ), 0.06f );
}

SW_TEST_FILE_END()
