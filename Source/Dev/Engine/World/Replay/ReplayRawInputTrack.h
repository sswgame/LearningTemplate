/**
 * @file ReplayRawInputTrack.h
 * @brief 리플레이의 원시 입력 트랙(QA 선택 트랙)입니다. 프레임마다 장치에 적용된 원시 이벤트를 담고, 가상 입력 원천으로 프레임 번호 그대로 재생하며, `.swreplay` 의 `RawInput` 덩이로 쓰고 읽습니다.
 * @details 녹화 · 재생하는 곳이 개발 도구(버그 리포트 · 시나리오 녹화 · 에디터 입력 맵)뿐이라 EngineDev 에 있다. 배포 리플레이가 싣는 것은 의도 트랙이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class DiskPath;
    class InputSubsystem;
    class ReplayFile;

    /**
     * @struct ReplayRawInputFrame
     * @brief 한 프레임에 장치에 적용된 원시 입력 이벤트 묶음입니다. 몇 번째 프레임인지는 목록에서의 위치이고, 녹화를 시작한 뒤 `recordFrame` 을 부른 순서입니다.
     */
    struct SW_DEV_ENGINE_API ReplayRawInputFrame
    {
        float32               _deltaTime{ 0.016667f }; ///< 녹화 때의 프레임 시간입니다. 표시와 길이 계산에만 쓰고, 재생은 프레임 번호로 합니다.
        vector<RawInputEvent> _listRawEvent{};
    };

    /**
     * @class ReplayRawInputTrack
     * @brief 입력 계층 QA 녹화입니다(키 바인딩과 포커스까지 재현). 게임플레이 리플레이와 네트워크가 싣는 것은 의도(`ReplayTrack::Intent`)이고 이 트랙은 선택입니다.
     * @details 재생은 `InputSubsystem::attachVirtualInput( track )` 로 붙여서 한다. 녹화한 n 번째 프레임의 이벤트를 붙인 뒤 n 번째 `beginFrame` 에 낸다
     *          (벽시계와 프레임 속도에는 영향받지 않는다). 일시정지는 떼는 것이고, 탐색은 `seekTo` 이다.
     *          파일에는 프레임마다 덩이 하나(틱 = 프레임 번호, 바이트 = `dt f32 · 이벤트 수 u32 · RawInputEvent` 그대로)를 쓴다. 배치가 다른 빌드의 녹화는 `ReplayFile` 의 빌드 id 가 거절한다.
     *          언리얼에는 같은 자리가 없다(Gauntlet 은 자동화 스크립트, DemoNetDriver 는 패킷). 유니티 Input System 의 `InputEventTrace` 가 같은 일을 한다.
     */
    REFLECT( DevReflect )
    class SW_DEV_ENGINE_API ReplayRawInputTrack final : public IVirtualInputSource
    {
    public:
        REFLECT_BODY( DevReflect );
        ReplayRawInputTrack();
        ~ReplayRawInputTrack() override = default;

        ReplayRawInputTrack( const ReplayRawInputTrack& )                = default;
        ReplayRawInputTrack& operator=( const ReplayRawInputTrack& )     = default;
        ReplayRawInputTrack( ReplayRawInputTrack&& ) noexcept            = default;
        ReplayRawInputTrack& operator=( ReplayRawInputTrack&& ) noexcept = default;

        /** @brief 녹화 한 번의 프레임 상한입니다(60 fps 로 1 시간). 녹화는 늘 상한이 있다(상한 없는 기록은 메모리를 끝없이 쓴다 — 유니티 `InputEventTrace` 도 고정 버퍼다). */
        static constexpr uint32 kMaxFrameCount = 216000;
        /**
         * @brief 입력 녹화를 시작합니다. 있던 프레임은 지우며, 프레임은 `recordFrame` 을 부른 순서입니다.
         * @param maxFrameCount 1 ~ `kMaxFrameCount`. 그 프레임 수를 채운 순간 녹화를 스스로 마칩니다. 범위 밖이면 오류를 남기고 녹화하지 않습니다(있던 프레임은 그대로).
         */
        void startRecording( uint32 maxFrameCount );
        /** @brief 이번 프레임에 장치에 적용된 원시 이벤트를 녹화합니다(`InputSubsystem::beginFrame` 뒤에 `getLastFrameEvents` 를 넘깁니다). @p deltaTime 은 실제 경과다(정지 · 배율 동안에도 입력 간격이 맞게). 상한에 닿으면 녹화를 마칩니다. */
        void recordFrame( RealSeconds deltaTime, const vector<RawInputEvent>& listEvent );
        /** @brief 입력 녹화를 마칩니다. */
        void stopRecording();

        void emitFrame( uint32 frameIndex, vector<RawInputEvent>& outListEvent ) override;
        bool isFinished( uint32 frameIndex ) const override { return frameIndex + _startFrameIndex >= getFrameCount(); }

        /**
         * @brief 장치 상태를 지우고 녹화한 [0, @p frameIndex) 프레임을 순서대로 재생해 그 프레임 직전 상태를 만듭니다(되감기와 탐색).
         * @details 이 트랙의 붙임은 먼저 풀어야 한다(다른 원천의 붙임은 그대로 둔다). 다음에 상태를 지우지 않고 붙이면(`attachVirtualInput( track, mode, false )`) @p frameIndex 부터 낸다.
         */
        void seekTo( InputSubsystem& input, uint32 frameIndex );

        /**
         * @brief 원시 입력 트랙만 든 `.swreplay` 로 저장합니다. 이 실행의 빌드 id(`ModuleRegistrationHostSubsystem::findThisBuildID`)가 없으면 로그를 남기고 false 입니다.
         * @details 부르는 곳은 개발 도구(`BugReport::capture` · 에디터 입력 맵 에셋 저장)다.
         */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /**
         * @brief `.swreplay` 의 원시 입력 트랙을 읽습니다. 형식이 다르거나 잘렸으면 false 를 반환하고 기존 상태는 그대로 둡니다.
         * @details 다른 빌드가 기록한 파일도 읽고 `Replay.RawInputOtherBuild` 경고만 남긴다(`ReplayFile::readFile` 에 빌드 id 없이 — 고친 빌드에서 버그 리포트 입력을 다시 튼다).
         */
        [[nodiscard]] bool loadFromFile( const DiskPath& filePath );

        /** @brief 녹화된 모든 프레임을 비웁니다. */
        void clear();

        bool   isRecording() const { return _bRecording == SW_TRUE; }
        uint32 getFrameCount() const { return static_cast<uint32>( _listFrame.size() ); }
        /** @brief 붙였을 때 원천 프레임 0 이 내는 녹화 프레임 번호입니다(`seekTo` 가 정합니다). */
        uint32  getStartFrameIndex() const { return _startFrameIndex; }
        float32 getTotalDuration() const;

        const vector<ReplayRawInputFrame>& getFrames() const { return _listFrame; }

    private:
        /** @brief 프레임마다 `RawInput` 덩이 하나를 @p outFile 에 더합니다. */
        FUNCTION( TestCallable )
        void writeChunks( ReplayFile& outFile ) const;
        /** @brief @p file 의 `RawInput` 덩이를 프레임 순서로 읽습니다(다른 트랙은 건너뜁니다). 덩이가 깨졌으면 로그를 남기고 false 이며 이 트랙은 그대로입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool readChunks( const ReplayFile& file, string_view sourceName );

    private:
        vector<ReplayRawInputFrame> _listFrame;
        uint32                      _startFrameIndex;
        uint32                      _maxFrameCount; ///< 녹화 중이면 1 ~ `kMaxFrameCount`(`startRecording`)
        uint8                       _bRecording : 1;
        [[maybe_unused]] uint8      _reserved   : 7;
    };
} // namespace sw
