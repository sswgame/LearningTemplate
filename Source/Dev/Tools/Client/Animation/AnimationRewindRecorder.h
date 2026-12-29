/**
 * @file AnimationRewindRecorder.h
 * @brief 애니메이션 되감기 기록기 — 유닛 · 스프라이트 애니메이터마다 최근 몇 초의 포즈(압축) · 그래프 상태 · 알림 · 커브 · 루트 모션을 고리 버퍼에 둡니다.
 * @details 언리얼 Rewind Debugger(Animation Insights)의 자리입니다. 기본은 꺼져 있고(`-gv_animationRewind=1` · 콘솔 `anim.rewind on` · 에디터 패널),
 *          개발 도구 소스라(DevTools) 배포 구성은 짓지 않습니다. 기록기는 애니메이션 시스템의 프레임 관찰자(`SW_ANIMATION_FRAME_HOOK` —
 *          `IAnimationFrameHook.h`)로 스스로 붙습니다: 기록은 평가가 끝난 뒤 게임 스레드에서 하고, 되감기(`setScrubTime`) 동안에는 평가를 대신해
 *          기록된 포즈를 유닛에 겁니다. 시스템의 기록기는 `AnimationRewindRecorder::find` 로 찾습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"
#include "Engine/Base/WorldOrigin.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationSubsystem;
    class Component;
    class Pose;
    class SkeletalMeshComponent;

    /** @brief 기록한 것의 종류입니다. */
    ENUM()
    enum class AnimationRewindType : uint8
    {
        Skeletal = 0, ///< 스켈레탈 유닛(포즈 + 상태)
        Sprite,       ///< 스프라이트 애니메이터(상태 · 프레임만)
    };

    /**
     * @struct AnimationRewindFrame
     * @brief 한 프레임의 기록입니다. 포즈는 본마다 회전 int16 넷(정규화 · w ≥ 0) · 이동 int16 셋(프레임의 최대 크기로 나눔) · (스케일이 1 이 아닌
     *        본이 있으면) 스케일 int16 셋입니다 — 원래 40 바이트가 14 바이트(스케일 있으면 20)입니다.
     */
    struct AnimationRewindFrame
    {
        float64             _time{ 0.0 };      ///< 기록기 시계(초)
        uint64              _frameIndex{ 0 };  ///< 애니메이션 시스템 프레임 번호
        float4x4            _absoluteMatrix{}; ///< 기록 때의 유닛 월드 행렬(절대 자리 — 원점이 옮겨져도 같은 곳, 그리기용)
        vector<uint8>       _poseByte;         ///< 압축 포즈(스프라이트는 비었다)
        AnimationDebugState _state;            ///< 그래프 상태 · 알림 · 커브 · 루트 모션 · 스프라이트 프레임
        float32             _translationRange{ 0.0f };
        float32             _scaleRange{ 0.0f }; ///< 스케일 양자화 범위(모든 스케일이 0 이면 0 이어도 스케일을 실었다 — `_bHasScale` 가 정한다)
        uint32              _boneCount{ 0 };
        bool                _bHasScale{ false }; ///< 본마다 스케일 셋을 실었다(1 이 아닌 스케일이 있었다). 해석기가 본 하나의 바이트 수를 이것으로 정한다
    };

    /**
     * @struct AnimationRewindTrack
     * @brief 기록 대상 하나의 고리 버퍼입니다. 대상이 사라져도 창을 벗어날 때까지 남습니다(죽기 직전을 되감아 볼 수 있다).
     */
    struct SW_DEV_TOOLS_API AnimationRewindTrack
    {
        ComponentHandle              _target;
        string                       _label; ///< 오브젝트 이름(기록을 시작할 때)
        AnimationRewindType          _type{ AnimationRewindType::Skeletal };
        vector<int32>                _listParentIndex;  ///< 스켈레톤 부모 번호(그리기용 — 기록을 시작할 때의 스켈레톤)
        vector<float3>               _listSegmentScale; ///< 지금 체형의 마디 비율(`Pose::getSegmentScales`) — 프레임마다 싣지 않고 마지막 값을 되감은 포즈에 건다
        vector<AnimationRewindFrame> _listFrame;        ///< 고리 — `_head` 가 가장 오래된 것
        uint32                       _head{ 0 };
        uint32                       _count{ 0 };

        /** @brief 오래된 것부터 @p order 번째 프레임입니다. */
        const AnimationRewindFrame& getFrame( uint32 order ) const { return _listFrame[( _head + order ) % _listFrame.size()]; }
        /** @brief @p time 이하의 마지막 프레임입니다(그 앞이면 첫 프레임). 비었으면 nullptr 입니다. */
        const AnimationRewindFrame* findFrame( float64 time ) const;
    };

    /**
     * @class AnimationRewindRecorder
     * @brief `AnimationSubsystem` 하나에 하나입니다. 게임 스레드에서만 씁니다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API AnimationRewindRecorder
    {
    public:
        REFLECT_BODY( DevReflect );
        AnimationRewindRecorder();

        /** @brief @p system 에 붙은 기록기입니다. 관찰자 등록이 없으면 nullptr 입니다. */
        [[nodiscard]] static AnimationRewindRecorder*       find( AnimationSubsystem& system );
        [[nodiscard]] static const AnimationRewindRecorder* find( const AnimationSubsystem& system );

        bool isEnabled() const { return _bEnabled == SW_TRUE; }

        /**
         * @brief 프로세스 전체의 기록 요청입니다(`-gv_animationRewind` · `-gv_animationRewindSeconds` — 콘솔 `anim.rewind` · 에디터 패널이 바꾼다).
         *        씬마다 있는 기록기가 평가 앞에서 따릅니다(`syncWithRequest`).
         */
        static void     setRecordingRequested( bool bRecord );
        static bool     isRecordingRequested();
        static void     setRequestedWindowSeconds( Duration seconds );
        static Duration getRequestedWindowSeconds();
        /** @brief 요청과 다르면 켜고 끄고 창을 맞춥니다. */
        void syncWithRequest();
        /** @brief 프레임을 마칩니다 — 창 밖을 버리고 시계를 흘립니다(평가 한 번에 한 번, 기록 뒤). */
        void endFrame( float32 deltaSeconds );
        /** @brief 스켈레탈 유닛의 이번 프레임을 기록합니다(평가 뒤 · 게임 스레드). */
        void recordMesh( const SkeletalMeshComponent& skeletalMesh, uint64 frameIndex );
        /** @brief 포즈가 없는 대상(스프라이트 애니메이터)의 상태를 기록합니다. */
        void recordState( const Component& target, AnimationRewindType type, const AnimationDebugState& state, uint64 frameIndex );

        /** @brief 되감기 시각을 정합니다(기록기 시계). 그동안 평가가 멈추고 기록된 포즈가 걸립니다. */
        void setScrubTime( float64 time );
        /** @brief 되감기를 끝냅니다. */
        void    clearScrub() { _bScrubbing = SW_FALSE; }
        bool    isScrubbing() const { return _bScrubbing == SW_TRUE; }
        float64 getScrubTime() const { return _scrubTime; }
        /** @brief 기록된 가장 이른 · 늦은 시각입니다(비었으면 둘 다 시계). */
        float64 getEarliestTime() const;
        float64 getLatestTime() const;

        const vector<AnimationRewindTrack>& getTracks() const { return _listTrack; }
        /** @brief 대상의 기록입니다. 없으면 nullptr 입니다. */
        const AnimationRewindTrack* findTrack( const ComponentHandle& target ) const;
        /** @brief 기록이 든 바이트(포즈 · 프레임 머리 · 상태 근사)입니다. */
        uint64 getByteCount() const { return _byteCount; }

        /** @brief 압축 포즈를 풉니다. 본 수가 다르면 @p outPose 를 맞춥니다. */
        static void decodePose( const AnimationRewindFrame& frame, Pose& outPose );
        /** @brief 풀어 낸 포즈의 본 자리(절대)를 구합니다 — 그리기용. */
        static void computeAbsoluteBonePositions( const AnimationRewindTrack& track, const AnimationRewindFrame& frame, vector<AbsolutePosition>& outListPosition );

    private:
        /** @brief 대상의 트랙을 찾거나 만듭니다. */
        AnimationRewindTrack& getOrCreateTrack( const Component& target, AnimationRewindType type );
        /** @brief 트랙에 프레임 자리를 하나 냅니다(창 밖이면 가장 오래된 것을 다시 쓴다). */
        AnimationRewindFrame& appendFrame( AnimationRewindTrack& track );
        /** @brief 창 밖 프레임과 빈 트랙을 버립니다. */
        void trimToSpan();

        /** @brief 트랙 목록에 맞춰 핸들 색인을 다시 짓습니다(트랙을 지운 뒤). */
        void rebuildTrackIndex();
        /** @brief 기록을 비웁니다. */
        void clear();
        /** @brief 기록을 켜고 끕니다. 끄면 기록을 비웁니다. */
        FUNCTION( TestCallable )
        void setEnabled( bool bEnabled );
        /** @brief 남길 시간(초)입니다. 줄이면 오래된 것부터 버립니다. */
        FUNCTION( TestCallable )
        void setWindowSeconds( Duration seconds );
        /** @brief 포즈를 압축합니다(테스트가 오차를 측정한다). */
        FUNCTION( TestCallable )
        static void encodePose( const Pose& pose, AnimationRewindFrame& outFrame );

    private:
        vector<AnimationRewindTrack> _listTrack;
        /** @brief 대상 핸들 → `_listTrack` 자리입니다. 유닛마다 프레임마다 트랙을 찾으므로 목록을 훑지 않는다(유닛 N 이면 프레임에 N²). */
        unordered_map<ComponentHandle, uint32> _mapTrackIndex;
        uint64                                 _byteCount; ///< 살아 있는 프레임의 바이트 합(패널이 프레임마다 읽으므로 모든 프레임을 다시 더하지 않는다)
        float64                                _clock;
        float64                                _scrubTime;
        Duration                               _window;
        uint8                                  _bEnabled   : 1;
        uint8                                  _bScrubbing : 1;
        [[maybe_unused]] uint8                 _reserved   : 6;
    };
} // namespace sw
