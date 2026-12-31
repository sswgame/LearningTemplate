// AudioSubsystemTest: 장치 출력을 잃으면 서비스가 오프라인 렌더로 넘기고 백오프 간격으로 기본 장치를 다시 연다(감사 P0-13). 가짜 출력 장치, 장치 스레드 없음.
// 장치 없이 선 서비스의 소리 창구가 같은 이벤트 라이브러리를 다시 올릴 때 읽어 둔 정의를 쓰는지도 여기서 본다.
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Audio/AudioSubsystemTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAudioOutputLoss )

namespace
{
    /**
     * @brief 장치가 있는지 테스트가 정하는 출력 장치입니다. 스트림은 열린 척만 한다(엔진을 당기지 않는다).
     * @details 서비스가 장치를 만들어 들어(합성) 테스트는 손잡이를 정적 칸으로 쥔다 — 케이스마다 `reset`.
     */
    class FakeOutputDevice final : public sw::IAudioOutputDevice
    {
    public:
        static inline int32 s_openCount        = 0;
        static inline bool  s_bDeviceAvailable = true;

        static inline sw::AudioChannelLayout s_deviceLayout = sw::AudioChannelLayout::Stereo; ///< 장치가 알리는 채널 배치다

        static void reset()
        {
            s_openCount        = 0;
            s_bDeviceAvailable = true;
            s_deviceLayout     = sw::AudioChannelLayout::Stereo;
        }
        static sw::unique_ptr<sw::IAudioOutputDevice> create( sw::AudioSubsystem& /*service*/ ) { return sw::make_unique<FakeOutputDevice>(); }

        bool openDevice( sw::AudioOutputDeviceInfo& outDevice ) override
        {
            ++s_openCount;
            if ( s_bDeviceAvailable == false )
                return false;
            outDevice._channelCount = sw::AudioChannelLayoutInfo::getChannelCount( s_deviceLayout );
            outDevice._channelMask  = sw::AudioChannelLayoutInfo::getChannelMask( s_deviceLayout );
            return true;
        }
        bool startOutput( sw::AudioChannelLayout layout ) override
        {
            (void)layout;
            return true;
        }
        void   stopOutput() override {}
        void   closeDevice() override {}
        uint64 getUnderrunCount() const override { return 0; }
    };

    /** @brief 엔진 설정 파일과 같은 다시 열기 간격 · 캐시 예산입니다(첫 1 초, 상한 30 초, 192 MB — `Config/Engine/EngineConfig.json`). */
    sw::AudioSettings makeOutputConfig()
    {
        sw::AudioSettings config;
        config._reopenFirstDelay   = sw::Duration::fromMilliseconds( 1000 );
        config._reopenMaxDelay     = sw::Duration::fromMilliseconds( 30000 );
        config._clipCacheMegabytes = 192;
        config._musicCrossfade     = sw::Duration::fromSeconds( 0.25 );
        return config;
    }
} // namespace

/**
 * @brief [AudioSubsystemTest] 잃은 출력은 오프라인 렌더로 넘기고(흐른 시간만큼만), 장치가 돌아오면 다시 연다
 * @details 예전에는 ALSA 가 복원에 지면 쉬지 않고 다시 썼고(오디오 시계가 실시간보다 빨리 흘렀다) XAudio2 는 유실을 몰라 렌더가 멈췄다 — 재생 끝남을 기다리는 게임 로직이 영영 기다렸다.
 *          변이: `OutputStream::closeIfLost` 를 빼면 오프라인 단언이, 오프라인 렌더를 빼면 프레임 아래 끝이, `retryOpen` 을 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( AudioSubsystemTest, OutputLossFallsBackToOfflineRender )
{
    FakeOutputDevice::reset();
    sw::AudioSubsystem service{ &FakeOutputDevice::create };
    SW_REQUIRE_TRUE( sw::AudioSubsystemTestAccess::initialize( service, makeOutputConfig() ) );
    SW_REQUIRE_TRUE( service.getOutput().isOpen() );
    SW_EXPECT_TRUE( sw::test::ReflectedFieldRead::read<sw::string>( service, "_mixerPath" ) == sw::engine::EngineScopeUtil::getSubsystem<sw::EngineDefaultAssets>()._audioMixer.get() ); // 믹서 경로는 표의 칸에서만 온다

    FakeOutputDevice::s_bDeviceAvailable = false;

    const int32  openCountBeforeLoss = FakeOutputDevice::s_openCount;
    const uint64 framesBeforeLoss    = service.getEngine().getStats()._renderedFrameCount;
    SW_EXPECT_LOG( "AudioSubsystem.OutputLost" );
    service.getOutput().notifyLost();                            // 장치 스레드가 알린다
    sw::AudioSubsystemTestAccess::update( service, 0.1f ); // 닫고 오프라인으로
    SW_EXPECT_FALSE( service.getOutput().isOpen() );
    int32 offlineTickCount = 1;
    for ( int32 tick = 0; tick < 12 && FakeOutputDevice::s_openCount == openCountBeforeLoss; ++tick, ++offlineTickCount )
    {
        sw::AudioSubsystemTestAccess::update( service, 0.1f ); // 첫 다시 열기는 [0, 첫 지연(1 초)] 안에 해 본다(지터 — 장치가 아직 없다)
    }
    SW_EXPECT_TRUE( FakeOutputDevice::s_openCount > openCountBeforeLoss );
    SW_EXPECT_FALSE( service.getOutput().isOpen() );

    // 오프라인 렌더는 흐른 시간만큼이다 — 넘으면 시계가 빨리 흐르고(옛 ALSA), 블록 하나보다 모자라면 렌더가 멈춘 것이다(옛 XAudio2).
    const uint64 renderedFrames = service.getEngine().getStats()._renderedFrameCount - framesBeforeLoss;
    const uint64 elapsedFrames  = static_cast<uint64>( offlineTickCount ) * ( sw::AudioBlockView::kSampleRate / 10 );
    SW_EXPECT_TRUE( renderedFrames <= elapsedFrames );
    SW_EXPECT_TRUE( renderedFrames + sw::AudioBlockView::kBlockFrameCount > elapsedFrames );

    FakeOutputDevice::s_bDeviceAvailable = true; // 헤드폰을 다시 꽂았다
    for ( int32 tick = 0; tick < 40 && service.getOutput().isOpen() == false; ++tick )
    {
        sw::AudioSubsystemTestAccess::update( service, 0.1f ); // 백오프(1 · 2 초 …) 안에 다시 연다
    }
    SW_EXPECT_TRUE( service.getOutput().isOpen() );
}

/**
 * @brief [AudioSubsystemTest] 5.1 장치를 잃고 스테레오 장치가 기본이 되면(헤드폰을 꽂음) 자동 스피커 모드는 스테레오로 내려 다시 연다
 * @details 변이: 다시 열 때 지금 레이아웃(5.1)의 채널 수만 보면 스테레오 장치를 끝없이 거절해 출력이 열리지 않는다.
 */
SW_TEST_CASE( AudioSubsystemTest, ReopenFollowsTheNewDeviceLayout )
{
    FakeOutputDevice::reset();
    FakeOutputDevice::s_deviceLayout = sw::AudioChannelLayout::Surround51;
    sw::AudioSubsystem service{ &FakeOutputDevice::create };
    SW_REQUIRE_TRUE( sw::AudioSubsystemTestAccess::initialize( service, makeOutputConfig() ) );
    SW_REQUIRE_TRUE( service.getEngine().getChannelLayout() == sw::AudioChannelLayout::Surround51 );

    FakeOutputDevice::s_deviceLayout = sw::AudioChannelLayout::Stereo;
    SW_EXPECT_LOG( "AudioSubsystem.OutputLost" );
    service.getOutput().notifyLost();
    for ( int32 tick = 0; tick < 40 && ( tick == 0 || service.getOutput().isOpen() == false ); ++tick )
    {
        sw::AudioSubsystemTestAccess::update( service, 0.1f ); // 백오프(1 · 2 초 …) 안에 다시 연다
    }
    SW_EXPECT_TRUE( service.getOutput().isOpen() );
    SW_EXPECT_TRUE( service.getEngine().getChannelLayout() == sw::AudioChannelLayout::Stereo );
}

/** @brief [AudioSubsystemTest] 다시 열기 상한이 첫 간격보다 작으면 초기화가 실패한다 — 코드 기본값으로 대신하지 않는다. */
SW_TEST_CASE( AudioSubsystemTest, InvalidReopenDelayFailsInitialize )
{
    FakeOutputDevice::reset();
    sw::AudioSubsystem service{ &FakeOutputDevice::create };
    sw::AudioSettings  config = makeOutputConfig();
    config._reopenMaxDelay    = config._reopenFirstDelay - sw::Duration::fromMilliseconds( 1 );
    SW_EXPECT_LOG( "AudioSubsystem.InvalidReopenDelay" );
    SW_EXPECT_FALSE( sw::AudioSubsystemTestAccess::initialize( service, config ) );
    SW_EXPECT_EQUAL( 0, FakeOutputDevice::s_openCount );
}

/**
 * @brief [AudioSubsystemTest] 앱이 멈추면 출력을 닫고 멈춘 동안은 렌더 · 다시 열기를 하지 않으며, 돌아오면 다음 갱신이 바로 연다(감사 P-6)
 * @details Android onPause · 브라우저 탭 숨김에 소리가 계속 나던 자리다. 변이: `OutputStream::update` 의 멈춤 확인을 빼면 렌더 단언이, `resume` 의 대기 0 을 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( AudioSubsystemTest, SuspendClosesOutputUntilResume )
{
    FakeOutputDevice::reset();
    sw::AudioSubsystem service{ &FakeOutputDevice::create };
    SW_REQUIRE_TRUE( sw::AudioSubsystemTestAccess::initialize( service, makeOutputConfig() ) );
    SW_REQUIRE_TRUE( service.getOutput().isOpen() );

    service.getOutput().suspend();
    SW_EXPECT_TRUE( service.getOutput().isSuspended() );
    SW_EXPECT_FALSE( service.getOutput().isOpen() );
    const int32  openCount = FakeOutputDevice::s_openCount;
    const uint64 frames    = service.getEngine().getStats()._renderedFrameCount;
    for ( int32 tick = 0; tick < 30; ++tick )
    {
        sw::AudioSubsystemTestAccess::update( service, 0.1f );
    }
    SW_EXPECT_EQUAL( openCount, FakeOutputDevice::s_openCount );
    SW_EXPECT_EQUAL( frames, service.getEngine().getStats()._renderedFrameCount );

    service.getOutput().resume();
    SW_EXPECT_FALSE( service.getOutput().isSuspended() );
    sw::AudioSubsystemTestAccess::update( service, 0.0f ); // 백오프를 기다리지 않는다
    SW_EXPECT_TRUE( service.getOutput().isOpen() );
}

/**
 * @brief [AudioSubsystemTest] 장치 없는 렌더를 워커에 넘겨도(보통 실행) 이 스레드에서 렌더한 것(결정적 실행)과 프레임마다 같은 상태를 게시한다
 * @details 표본이 자리마다 다른 클립을 내고 프레임마다 렌더한 양 · 살아 있는 보이스 · 버스 출력 피크를 견준다. 클립(0.5 초)은 중간에 끝난다.
 *          변이: `completeFrame` 이 기다리지 않으면 렌더한 프레임 수가 흐른 시간에 못 미친다.
 */
SW_TEST_CASE( AudioSubsystemTest, WorkerRenderMatchesRenderInPlace )
{
    SW_REQUIRE_TRUE( sw::engine::EngineScopeUtil::getSubsystem<sw::TaskSubsystem>().getWorkerCount() > 0 ); // 워커가 없으면 직렬끼리 견주게 된다
    constexpr uint32                  kFrameCount = 20;
    const sw::hashed_string           clipPath( "test/worker_render.wav" );
    sw::shared_ptr<sw::AudioClipData> pClip = sw::make_shared<sw::AudioClipData>();
    pClip->_frameCount                      = sw::AudioBlockView::kSampleRate / 2;
    pClip->_sampleRate                      = sw::AudioBlockView::kSampleRate;
    pClip->_channelCount                    = 1;
    pClip->_listSample.resize( pClip->_frameCount );
    for ( uint32 frame = 0; frame < pClip->_frameCount; ++frame )
    {
        pClip->_listSample[frame] = 0.5f * static_cast<float32>( frame ) / static_cast<float32>( pClip->_frameCount );
    }

    sw::vector<float64> arrListState[2];
    for ( const bool bInPlace : { true, false } )
    {
        const sw::test::ScopedDeterministicRunPolicy policy{ bInPlace };
        SW_REQUIRE_TRUE( sw::FrameJob::isBackgroundAvailable() == ( bInPlace == false ) );
        sw::AudioSubsystem service{ nullptr }; // 장치 없이 선다
        SW_REQUIRE_TRUE( sw::AudioSubsystemTestAccess::initialize( service, makeOutputConfig() ) );
        service.getEngine().getClipCache().addClip( clipPath, pClip );
        SW_REQUIRE_TRUE( service.getEngine().playClip( clipPath, sw::hashed_string( "sfx" ), sw::AudioEngine::ClipPlayParams{} ).isValid() );

        sw::vector<float64>&           listState = arrListState[bInPlace ? 0 : 1];
        sw::vector<sw::AudioBusStatus> listBus;
        for ( uint32 frame = 0; frame < kFrameCount; ++frame )
        {
            sw::AudioSubsystemTestAccess::update( service, 0.05f );
            const sw::AudioEngineStats stats = service.getEngine().getStats();
            listState.push_back( static_cast<float64>( stats._renderedFrameCount ) );
            listState.push_back( static_cast<float64>( stats._voiceCount ) );
            service.getEngine().getBusStatuses( listBus );
            for ( const sw::AudioBusStatus& bus : listBus )
            {
                listState.push_back( static_cast<float64>( bus._peak ) );
            }
        }
        const uint64 elapsedFrames  = static_cast<uint64>( kFrameCount ) * ( sw::AudioBlockView::kSampleRate / 20 );
        const uint64 renderedFrames = service.getEngine().getStats()._renderedFrameCount;
        SW_EXPECT_TRUE( renderedFrames + 2 * sw::AudioBlockView::kBlockFrameCount > elapsedFrames ); // 소수 프레임 오차까지 블록 둘 안이다
        SW_EXPECT_TRUE( sw::ContainerUtil::containsIf( listState, []( float64 value )
        { return 0.0 < value && value < 1.0; } ) ); // 소리가 났다(피크)
    }
    SW_EXPECT_TRUE( arrListState[0] == arrListState[1] );
}

/**
 * @brief [AudioSubsystemTest] 같은 이벤트 라이브러리를 내렸다 다시 올리면(게임 인스턴스가 다시 섰다) 파일이 그대로일 때 다시 읽지 않고 읽어 둔 정의를 엔진에 올리며, 파일이 바뀌면 새로 읽는다
 * @details "다시 읽지 않았다" 는 계측 칸(`AudioSubsystem::SoundPlayer::kEventLibraryCacheName`)의 적중 · 실패 수로 본다. 엔진에 올리는 길은 두 갈래가 같아 올릴 때마다 이벤트가 엔진에 있다.
 *          변이: 늘 읽으면 둘째 올리기에서 실패 수가 오르고, 지문을 보지 않고 경로만 견주면 고친 파일의 새 이벤트가 엔진에 없다.
 */
SW_TEST_CASE( AudioSubsystemTest, UnchangedEventLibraryIsLoadedFromTheKeptDefinition )
{
    const sw::hashed_string             stepEvent( "Kept.Step" );
    const sw::hashed_string             jumpEvent( "Kept.Jump" );
    sw::vector<sw::hashed_string>       listEvent; // 엔진에 올라 있는 이벤트 이름(`AudioEngine::collectEventNames`)
    const sw::test::ScopedScratchDomain domain;
    const sw::AbsolutePath              filePath  = domain.makeDiskPath( "kept.audioevents.xml" );
    const sw::AssetID                   libraryID = sw::test::ScopedScratchDomain::makeID( "kept.audioevents.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, sw::string_view( R"(<AudioEventLibrary><_listEvent>
        <AudioEventDef _name="Kept.Step" _bus="sfx"><_listClip><AudioClipEntry _path="dev/engine/voice/test_line.wav" /></_listClip></AudioEventDef>
    </_listEvent></AudioEventLibrary>)" ) )
                         .has_value() );

    sw::AudioSubsystem service{ nullptr }; // 장치 없이 선다
    SW_REQUIRE_TRUE( sw::AudioSubsystemTestAccess::initialize( service, makeOutputConfig() ) );
    // 이벤트의 클립은 올릴 때 디코드를 청한다 — 같은 열쇠의 가짜 클립을 미리 넣어 워커 디코드가 돌지 않게 한다(경로는 있는 파일이라 참조 검사에 걸리지 않는다).
    sw::shared_ptr<sw::AudioClipData> pClip = sw::make_shared<sw::AudioClipData>();
    pClip->_listSample.assign( sw::AudioBlockView::kSampleRate, 0.25f );
    pClip->_frameCount   = sw::AudioBlockView::kSampleRate;
    pClip->_sampleRate   = sw::AudioBlockView::kSampleRate;
    pClip->_channelCount = 1;
    service.getEngine().getClipCache().addClip( sw::hashed_string( "dev/engine/voice/test_line.wav" ), std::move( pClip ) );

    sw::AudioSubsystem::SoundPlayer&    player = service.getSoundPlayer();
    const sw::CacheStatsCounters* const pStats = sw::CacheStatsHandleTestAccess::getCounters( sw::CacheStats::getOrCreate( sw::AudioSubsystem::SoundPlayer::kEventLibraryCacheName ) );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const uint64 hitCount  = pStats->getHitCount();
    const uint64 missCount = pStats->getMissCount();

    SW_REQUIRE_TRUE( player.loadEvents( libraryID ) );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    service.getEngine().collectEventNames( listEvent );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( listEvent, stepEvent ) );
    player.unloadEvents( libraryID.view() ); // 인스턴스가 내려갔다
    service.getEngine().collectEventNames( listEvent );
    SW_EXPECT_FALSE( sw::VectorUtil::contains( listEvent, stepEvent ) );

    // 다시 섰다 — 파일이 그대로면 읽어 둔 정의를 올린다.
    SW_REQUIRE_TRUE( player.loadEvents( libraryID ) );
    SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    service.getEngine().collectEventNames( listEvent );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( listEvent, stepEvent ) );
    player.unloadEvents( libraryID.view() );

    // 파일이 바뀌면 새로 읽는다.
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, sw::string_view( R"(<AudioEventLibrary><_listEvent>
        <AudioEventDef _name="Kept.Step" _bus="sfx"><_listClip><AudioClipEntry _path="dev/engine/voice/test_line.wav" /></_listClip></AudioEventDef>
        <AudioEventDef _name="Kept.Jump" _bus="sfx"><_listClip><AudioClipEntry _path="dev/engine/voice/test_line.wav" /></_listClip></AudioEventDef>
    </_listEvent></AudioEventLibrary>)" ) )
                         .has_value() );
    SW_REQUIRE_TRUE( player.loadEvents( libraryID ) );
    SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() );
    SW_EXPECT_EQUAL( missCount + 2, pStats->getMissCount() );
    service.getEngine().collectEventNames( listEvent );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( listEvent, jumpEvent ) );
    player.unloadEvents( libraryID.view() );
}

SW_TEST_FILE_END()
