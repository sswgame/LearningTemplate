// LightAssetTableTest — 빛이 가리키는 파일(IES)을 수집이 기다리지 않고 워커가 읽는다: 읽는 동안은 프로필 없음, 도착하면 구운 표가 그대로 붙는다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Graphics/Lighting/IESProfile.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestLightAssetTable )

using namespace sw;

namespace
{
    /** @struct HeldWorkers @brief 사는 동안 엔진 워커를 모두 붙들어, 그사이 요청한 읽기가 끝나지 않게 합니다. 사라질 때 놓고 남은 태스크를 끝냅니다. */
    struct HeldWorkers
    {
        TaskSubsystem& _taskSubsystem;
        atomic<uint32> _heldCount{ 0 };
        atomic<bool>   _bRelease{ false };

        HeldWorkers()
            : _taskSubsystem{ engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() }
        {
            const uint32 workerCount = _taskSubsystem.getWorkerCount();
            SW_EXPECT_TRUE( workerCount > 0 );
            for ( uint32 index = 0; index < workerCount; ++index )
            {
                TaskHandle holder = _taskSubsystem.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( TaskDelegate, [this]()
                {
                    _heldCount.fetch_add( 1, std::memory_order_acq_rel );
                    while ( _bRelease.load( std::memory_order_acquire ) == false )
                    {
                        ThreadUtil::yield();
                    }
                } ) );
                holder.submit();
            }
            SW_EXPECT_TRUE( test::TestRunner::waitUntil( [this, workerCount]()
            { return _heldCount.load( std::memory_order_acquire ) == workerCount; } ) );
        }
        ~HeldWorkers()
        {
            _bRelease.store( true, std::memory_order_release );
            _taskSubsystem.waitAll( "LightAssetTableTest" );
        }
        HeldWorkers( const HeldWorkers& )            = delete;
        HeldWorkers& operator=( const HeldWorkers& ) = delete;
    };

    /** @brief @p text 를 임시 도메인의 `.ies` 로 쓰고 그 경로 열쇠를 돌려줍니다. */
    hashed_string writeProfile( const test::ScopedScratchDomain& domain, const utf8* pFileName, string_view text )
    {
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), text ).has_value() );
        return hashed_string( test::ScopedScratchDomain::makeID( pFileName ).view() );
    }

    /** @brief 빛 하나가 @p path 를 쓰는 수집 한 번입니다. 프로필의 첫 원소 번호를 돌려줍니다. */
    int32 collectProfile( LightProbeElementBuilder& builder, const hashed_string& path )
    {
        builder.begin();
        const int32 base = builder.appendLightProfile( path );
        builder.finish();
        return base;
    }
} // namespace

/**
 * @brief [LightAssetTableTest] 처음 보는 프로필은 수집이 읽지 않는다. 읽는 동안은 프로필 없음이고 읽는 중인 수에 들며, 도착한 다음 수집은 동기로 읽은 것과 같은 표를 붙인다
 * @details 변이: 수집이 그 자리에서 읽으면 워커를 붙든 동안의 첫 단언이, 도착을 옮겨 쥐지 않으면 둘째 수집이 진다.
 */
SW_TEST_CASE( LightAssetTableTest, ProfileArrivesFromAWorkerWithTheSameElements )
{
    const test::ScopedScratchDomain domain;
    const hashed_string             path = writeProfile( domain, "lightassetarrive.ies", "TILT=NONE\n1 1000 1 2 1 1 2 0 0 0\n1 1 50\n0 90\n0\n100 40\n" );
    LightProbeElementBuilder        builder;
    {
        HeldWorkers held;
        SW_EXPECT_TRUE( collectProfile( builder, path ) == shaderslot::kLightNoProfile );
        SW_EXPECT_EQUAL( 1u, builder.countLoadingProfiles() );
        SW_EXPECT_NULL( builder.getElements() );
    }

    SW_EXPECT_EQUAL( 0, collectProfile( builder, path ) );
    SW_EXPECT_EQUAL( 0u, builder.countLoadingProfiles() );
    const shared_ptr<const LightProbeElements> pListElement = builder.getElements();
    SW_REQUIRE_NOT_NULL( pListElement );

    const shared_ptr<const IESProfile> profile = SharedAssetCache<IESProfile>::load( path.view() ).snapshot();
    SW_REQUIRE_NOT_NULL( profile.get() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( IESProfile::kBakedFloat4Count ) * 4u, profile->_listBakedValue.size() );
    SW_REQUIRE_TRUE( pListElement->_listElement.size() >= IESProfile::kBakedFloat4Count );
    for ( uint32 index = 0; index < IESProfile::kBakedFloat4Count; ++index )
    {
        const float4& element = pListElement->_listElement[index];
        SW_EXPECT_NEAR( profile->_listBakedValue[index * 4u], element._x, 0.0f );
        SW_EXPECT_NEAR( profile->_listBakedValue[index * 4u + 3u], element._w, 0.0f );
    }

    // 한 수집을 쉰 빛(깜빡임)이 돌아와도 다시 읽지 않는다.
    builder.begin();
    builder.finish();
    HeldWorkers held;
    SW_EXPECT_EQUAL( 0, collectProfile( builder, path ) );
}

/** @brief [LightAssetTableTest] 못 읽은 프로필은 쓰는 동안 다시 요청하지 않고(프레임마다 오류가 쌓이지 않는다), 쓰는 빛이 빠졌다 돌아오면 다시 읽는다 */
SW_TEST_CASE( LightAssetTableTest, FailedProfileIsRequestedAgainOnlyAfterItWasUnused )
{
    const test::ScopedScratchDomain domain;
    const hashed_string             path = writeProfile( domain, "lightassetbroken.ies", "no tilt line\n" );
    LightProbeElementBuilder        builder;
    SW_EXPECT_LOG( "IESProfile.ParseFailed" );
    {
        HeldWorkers held;
        SW_EXPECT_TRUE( collectProfile( builder, path ) == shaderslot::kLightNoProfile );
    }

    HeldWorkers held;
    SW_EXPECT_TRUE( collectProfile( builder, path ) == shaderslot::kLightNoProfile );
    SW_EXPECT_EQUAL( 0u, builder.countLoadingProfiles() );

    builder.begin();
    builder.finish();
    SW_EXPECT_TRUE( collectProfile( builder, path ) == shaderslot::kLightNoProfile );
    SW_EXPECT_EQUAL( 1u, builder.countLoadingProfiles() );
}

SW_TEST_FILE_END()
