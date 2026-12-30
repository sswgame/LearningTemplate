/**
 * @file SequenceTimelineUtil.h
 * @brief 시퀀스의 바인딩을 씬 오브젝트로 풀고, 키 트랙 대상의 값을 읽고, 갱신이 낸 카메라 신호를 모읍니다. 재생이 쥐는 상태와 적용은 `SequencePlayback` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Core/PlaybackSegment.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimatedValue;
    struct SequencePlaybackStep;

    class Component;
    class GameObject;
    class GameObjectManager;

    /** @brief 시퀀스가 카메라 쪽에 내는 신호의 종류입니다. 듣는 쪽(게임 프레임워크의 카메라)이 블렌드 · 흔들림 · 대기 뷰로 바꿉니다. */
    ENUM()
    enum class SequenceCameraSignalType : uint8
    {
        CutBegin       ENUMERATOR( DisplayName = "cut" ) = 0,      ///< 덮는 카메라 컷이 바뀌었다 — 대상 카메라의 디렉터가 `_preset` 을 켠다
        CinematicBegin ENUMERATOR( DisplayName = "blend in" ),     ///< 컷이 없던 때 첫 컷이 시작했다 — 게임 카메라 화면에서 `_blend` 동안 섞어 들어간다
        CinematicEnd   ENUMERATOR( DisplayName = "blend out" ),    ///< 덮던 컷이 모두 끝났다(재생을 멈춘 때 포함) — 마지막 컷 화면에서 게임 카메라로 `_blend` 동안 섞어 나온다
        CutPrewarm     ENUMERATOR( DisplayName = "standby view" ), ///< 컷이 `_framesUntil` 프레임 뒤에 시작한다 — 그 카메라를 "곧 볼 시점(대기 뷰)" 으로 등록할 때(언리얼 preroll)
        PlaybackEnd    ENUMERATOR( DisplayName = "playback end" ), ///< 재생이 끝났다(끝 · 멈춤 — 컷이 덮고 있었으면 `CinematicEnd` 다음). 항목 · 대상이 없다
        Shake          ENUMERATOR( DisplayName = "shake" ),        ///< 카메라 흔들림 항목이 시작했다 — 대상 카메라를 구간 길이만큼 흔든다
    };

    /**
     * @brief 시퀀스 카메라 신호 하나입니다. 항목은 신호를 낸 순간의 사본이라 에셋이 바뀌어도 유효합니다.
     * @details 프레임 단위 값만 타임라인이 채우고, 초 단위 값(`_secondsUntil`, `_duration`, 컷 바뀜의 `_blend`)과 대상(`_target`)은 재생 빠르기와 바인딩을 아는
     *          `SequencePlayerComponent` 가 채운다. 프레임에서 바꾼 초 칸은 모두 벽시계 초다(`SequenceTimelineUtil::toWallSeconds` — 2 배속이면 반).
     */
    struct SequenceCameraSignal
    {
        SequenceTrackItem        _item{};                               ///< 그 컷 · 흔들림 항목(끝 신호는 덮던 마지막 컷)
        GameObjectHandle         _target{};                             ///< 항목의 바인딩이 묶인 오브젝트(컷 카메라 · 흔들 카메라). 묶이지 않았으면 무효다
        int32                    _framesUntil{ 0 };                     ///< 대기 뷰: 컷 시작까지 남은 프레임
        float32                  _secondsUntil{ 0.0f };                 ///< 대기 뷰: 컷 시작까지 남은 벽시계 초
        Duration                 _duration{};                           ///< 흔들림: 구간 길이(벽시계 초)
        Duration                 _blend{};                              ///< 시네마틱 시작 · 끝 · 컷 바뀜: 섞는 시간(초). 0 이면 끊어 바꾼다(컷 바뀜은 `_blendFrames` 를 플레이어가 벽시계 초로 바꾼다)
        int32                    _blendFrames{ 0 };                     ///< 컷 바뀜: 앞 컷에서 섞는 프레임(그 컷의 Ease In, 역방향이면 Ease Out). 0 이면 끊는다
        BlendCurve               _blendCurve{ BlendCurve::SmoothStep }; ///< 컷 바뀜: 섞는 곡선(그 컷의 이징 곡선)
        SequenceCameraSignalType _type{ SequenceCameraSignalType::CutBegin };
    };

    /**
     * @struct SequenceBindingSlot
     * @brief 씬의 바인딩 하나 — 시퀀스의 바인딩 id 에 묶인 오브젝트입니다(유니티 PlayableDirector 의 바인딩 표 한 줄).
     * @details 오브젝트는 핸들 PROPERTY 라 씬 파일에는 씬 오브젝트의 파일 id 로 적히고 로드 때 이 실행의 오브젝트로 바뀐다(`ObjectStateBatch`) — 이름을 바꿔도 끊기지 않는다.
     */
    REFLECT()
    struct SW_API SequenceBindingSlot
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Tooltip = "Binding id in the sequence" )
        uint32 _binding{ kSequenceNoBinding };
        PROPERTY( Tooltip = "Scene object the binding drives" )
        GameObjectHandle _object{};
    };

    /** @brief 시퀀스가 스폰한 오브젝트 하나입니다. 항목 번호로 어느 스폰 항목의 것인지 안다. 스폰에 실패했으면 `_object` 가 무효이고 그 구간이 끝날 때까지 다시 시도하지 않는다. */
    struct SequenceSpawnedObject
    {
        uint32           _itemIndex{ 0 };
        GameObjectHandle _object{};
    };

    /**
     * @brief 바인딩 id 를 오브젝트로 푸는 창입니다. 스폰 바인딩은 시퀀스가 스폰한 오브젝트, 나머지는 씬의 바인딩 표(`SequenceBindingSlot`)입니다. 이름으로 찾는 길은 없다.
     * @details 가리키는 것은 부르는 쪽(플레이어 · 에디터 미리보기)이 쥔다. 창은 한 호출 동안만 쓴다.
     */
    struct SW_API SequenceBindingView
    {
        const SequenceAsset*                 _pAsset{ nullptr };
        const vector<SequenceBindingSlot>*   _pListSlot{ nullptr };
        const vector<SequenceSpawnedObject>* _pListSpawned{ nullptr };

        /** @brief 바인딩 @p bindingID 의 오브젝트 핸들입니다. 스폰 바인딩이면 스폰한 오브젝트(아직 없으면 무효), 아니면 표의 칸이고 칸이 없으면 무효입니다. */
        [[nodiscard]] GameObjectHandle findHandle( uint32 bindingID ) const;
        /**
         * @brief 모든 바인딩을 `findHandle` 과 같은 우선순위로 한 번에 풉니다(@p outMapHandle 을 비우고 채운다). 없는 id 는 `findHandle` 이 무효를 주는 것과 같습니다.
         * @details 바인딩마다 `findHandle` 을 부르면 그때마다 항목 표를 훑는다(1024 × 4096) — 모든 바인딩을 프레임마다 보는 창이 씁니다.
         */
        void collectHandles( unordered_map<uint32, GameObjectHandle>& outMapHandle ) const;
    };

    /**
     * @brief 키 트랙 종류의 값 코드 — 프레임의 키 값을 대상에 쓰기, 대상의 지금 값을 채널 순서로 읽기, 읽은 값을 그대로 되돌려 쓰기입니다. 종류 표의 줄이 가리킨다(`SequenceAsset::TrackTypeInfo::_pHandler`).
     * @details 대상(@p pTarget)은 nullptr 이 아니다 — 부르는 쪽(`SequencePlayback` · `readTrackValues`)이 먼저 본다. 읽기는 대상에 그 값이 없으면 false 다.
     */
    struct SequenceTrackHandler
    {
        void ( *_pApply )( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame );
        bool ( *_pRead )( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutValues );
        void ( *_pWrite )( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pValues );
    };

    /**
     * @brief 재생 · 에디터 · 게임이 함께 쓰는, 상태 없는 시퀀서 도우미입니다.
     */
    struct SW_API SequenceTimelineUtil
    {
        /** @brief 바인딩 @p bindingID 가 묶인 살아 있는 오브젝트입니다. 관리자가 없거나 묶이지 않았거나 지워졌으면 nullptr 입니다. 재생 · 미리보기 · 에디터의 키 찍기가 같은 규칙을 쓴다. */
        static GameObject* findTarget( GameObjectManager* pManager, const SequenceBindingView& bindings, uint32 bindingID );
        /**
         * @brief 재생에 필요한 바인딩 가운데 씬에 묶이지 않은 것을 @p outListBindingID 에 채웁니다(스폰 바인딩과 대상이 없어도 되는 항목은 빼고).
         * @details 재생이 시작 전에 부른다 — 묶이지 않은 채 틀면 클립 · 키가 조용히 아무것도 몰지 않는다(이름 찾기로 돌아가는 길은 없다).
         */
        static void collectUnboundBindings( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, vector<uint32>& outListBindingID );
        /**
         * @brief 프로퍼티 트랙의 `<컴포넌트>.<경로>` 를 대상에서 찾아 지금 값을 읽습니다(`Component::readAnimatedValue`).
         * @param outPath 컴포넌트 이름 뒤의 경로입니다(트랙 글을 가리킨다).
         */
        [[nodiscard]] static bool readProperty( GameObject* pTarget, const SequenceKeyTrack& track, Component*& pOutComponent, string_view& outPath, AnimatedValue& outValue );
        /**
         * @brief 키 트랙 대상의 지금 값을 채널 순서로 읽습니다(트랜스폼은 로컬 이동, 회전(라디안), 크기이고, 리그 슬롯은 가중치, 프로퍼티는 그 값, 렌즈는 화각 · 초점 · 조리개 · 시프트입니다).
         * @details 에디터의 키 찍기(지금 상태를 키로)와 재생 전 상태 기억(`SequencePlayback::captureRestore`)이 같은 읽기를 쓴다. 값은 float64 다 — 프로퍼티(int32 · int64 · float64)를
         *          되돌릴 때 float32 로 줄이면 2^24 위 정수가 반올림된다. 키는 float32 라 키를 찍는 쪽이 줄인다.
         * @return 대상, 컴포넌트, 숫자 프로퍼티를 찾지 못하거나 @p valueCapacity 가 채널 수보다 작으면 false 입니다.
         */
        [[nodiscard]] static bool readTrackValues( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutArrValue, uint32 valueCapacity );
        /**
         * @brief 시퀀스 @p frames 프레임이 벽시계로 걸리는 시간입니다(÷ fps ÷ |속도|). 2 배속이면 반이다.
         * @details 자막이 보이는 시간과 카메라 신호의 초 칸(대기 뷰까지 남은 시간 · 흔들림 길이 · 컷 사이 섞임)이 모두 이 한 식으로 바꾼다. fps > 0, 속도 ≠ 0 이어야 한다(단언).
         */
        [[nodiscard]] static Duration toWallSeconds( int32 frames, float32 framesPerSecond, float32 playRate );
        /**
         * @brief 플레이어의 갱신 하나 동안의 카메라 신호를 @p outListSignal 에 덧붙입니다.
         * @details 순서는 컷 바뀜, 시네마틱 시작 · 끝, 대기 뷰, 흔들림이다(구간이 둘이면 구간마다). 듣는 쪽은 컷의 프리셋을 먼저 켜고 그 위에 게임 화면에서 섞는다.
         *          앞에 덮던 컷은 시작 갱신이면 없고, 아니면 갱신 전 프레임의 컷이다 — 구간이 둘이면 첫 구간 끝의 컷을 지나 이어진다(같은 컷이 끝과 처음을 덮으면 시네마틱이 끊기지 않는다).
         *          대기 뷰는 정방향 구간만(곧 볼 컷은 앞으로 갈 때의 말이다), 흔들림은 양방향으로 시작 문턱을 지날 때 낸다. 점프 갱신은 컷만 견준다.
         */
        static void collectPlaybackCameraSignals( const SequenceAsset& asset, const SequencePlaybackStep& step, vector<SequenceCameraSignal>& outListSignal );

    private:
        /** @brief 덮는 컷이 @p pPreviousCut 에서 @p pCut 으로 바뀐 신호(컷 바뀜 · 시네마틱 시작 · 끝)를 덧붙입니다. @p bForward 는 컷 사이 섞임에 구간 머리 · 꼬리 중 어느 쪽을 쓸지입니다. */
        static void appendCutSignals( const SequenceAsset& asset, const SequenceTrackItem* pCut, const SequenceTrackItem* pPreviousCut, bool bForward,
                                      vector<SequenceCameraSignal>& outListSignal );
        /** @brief 구간 @p segment 에서 문턱을 넘은 대기 뷰 · 흔들림 신호를 덧붙입니다. */
        static void appendCrossingSignals( const SequenceAsset& asset, const PlaybackSegment<int32>& segment, vector<SequenceCameraSignal>& outListSignal );
    };
} // namespace sw
