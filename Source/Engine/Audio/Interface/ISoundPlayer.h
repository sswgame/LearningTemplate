/**
 * @file ISoundPlayer.h
 * @brief 엔진 · 게임 코드가 소리를 내는 창구입니다 — 오디오 헤더(`Engine/Audio`)를 읽지 않고 소리를 냅니다.
 * @details 구현은 오디오 서비스의 멤버(`AudioSubsystem::SoundPlayer`)이고 기동 단계가 엔진 서브시스템 칸으로 건다. 전용 서버는 오디오 폴더를 짓지 않아 칸이 비고,
 *          부르는 쪽(애니메이션 알림 · 시퀀서 소리 구간 · 립싱크 · `GameSound`)은 아무것도 내지 않는다(서버는 소리 파일도 읽지 않는다 — `AssetPaths::isExcludedForHost`).
 *          서브시스템 칸의 정의는 이 폴더에 있어 오디오를 짓지 않는 구성에서도 칸을 읽는 쪽이 링크된다(`ISubtitleSink` 와 같은 모양).
 *          언리얼 데디케이티드 서버의 NullAudioDevice 자리를 "칸이 비었다" 로 둔다 — 서버는 오디오 코드를 싣지 않는다(기억).
 */
#pragma once
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineFwd.h"

namespace sw
{
    class GameObject;

    /** @brief 재생 하나의 번호입니다(오디오 엔진의 재생 id 와 같은 값). 내지 않았으면 0 입니다. */
    using SoundPlayingID = TypedID<struct SoundPlayingIDTag, uint64>;
    /** @brief 부른 쪽이 쥔 소리 자리(에미터) 하나의 번호입니다(`postEventHeld`). 없으면 0 입니다. */
    using HeldEmitterID = TypedID<struct SoundEmitterIDTag, uint64>;

    /**
     * @brief 이벤트 하나를 낼 자리입니다(`ISoundPlayer::postEvent`). 자리 칸이 모두 비면 2D(공간화 없음)입니다.
     * @details Wwise `PostEvent( event, gameObject )` 처럼 입구는 하나이고 자리는 인자다(언리얼은 `PlaySound2D` · `SpawnSoundAtLocation` · `SpawnSoundAttached` 로 나눈다).
     *          `_pTarget` 과 `_position` 을 함께 채우면 단언이다.
     */
    struct PostEventDesc
    {
        hashed_string    _eventName;
        optional<float3> _position{}; ///< 월드 위치 하나에서 내는 원샷(따라 움직이지 않는다)
        /** @brief 이 오브젝트의 에미터(`AudioEmitterComponent`)에서 내 오브젝트를 따라 움직입니다. 에미터가 없으면 데이터 결함이라 오류를 남기고 0 입니다. */
        GameObject* _pTarget{ nullptr };
        /** @brief `_position` 의 원샷이 이 오브젝트의 시계(배속 · 정지 · 되감기)를 따릅니다. 자리가 없거나(2D) `_pTarget` 이면 보지 않습니다. */
        const GameObject* _pClockSource{ nullptr };
    };

    /** @class ISoundPlayer @brief 소리를 오디오 엔진에 넘기는 쪽입니다. 게임 스레드에서 부릅니다. */
    class SW_API ISoundPlayer
    {
    public:
        /** @brief `stop` · `releaseHeldEmitter` 에 넘기면 이벤트가 정한 페이드를 씁니다(음수 길이). */
        static constexpr Duration kEventFade = Duration::fromSeconds( -1 );

        virtual ~ISoundPlayer() = default;

        /**
         * @brief 클립 · 소리 그래프 하나를 비동기로 냅니다. 버스가 비면 sfx 입니다. 돌려준 번호로 `stop` 합니다. 경로가 비었거나 에셋이 없으면 0 입니다.
         * @param pClockSource 소리를 내는 오브젝트입니다. 그 시계(배속 · 정지 · 되감기)를 따릅니다. UI · 내레이션처럼 주인이 없으면 nullptr 입니다.
         */
        virtual SoundPlayingID play( const AssetID& assetID, const hashed_string& bus, const GameObject* pClockSource ) = 0;
        /** @brief 배경 음악을 바꿉니다(같은 곡이면 다시 시작하지 않는다). */
        virtual bool playMusic( const AssetID& assetID ) = 0;
        /** @brief 적응형 음악(`*.music.xml`)을 시작 구간부터 냅니다. 같은 음악이 나고 있으면 그대로 둡니다. 못 읽거나 검사를 통과하지 못하면 false 입니다. */
        [[nodiscard]] virtual bool playAdaptiveMusic( const AssetID& assetID ) = 0;
        /** @brief 나고 있는 음악(배경 음악 · 적응형)을 멈춥니다. */
        virtual void stopMusic() = 0;
        /** @brief 나고 있는 음악을 멈추거나 이어 냅니다. 적응형 음악의 구간 시계(`findMusicSeconds`)도 소리와 함께 서고 이어집니다. */
        virtual void setMusicPaused( bool bPaused ) = 0;
        /**
         * @brief 적응형 음악의 지금 구간이 시작한 뒤로 흐른 시간(초)입니다. 나는 적응형 음악이 없으면 nullopt 입니다.
         * @details 오디오 장치가 렌더한 프레임으로 센 구간 시계다(블록마다 게시) — 소리와 어긋나지 않아 리듬 판정이 벽시계 대신 읽는다(언리얼 Quartz 시계 자리).
         */
        virtual optional<float32> findMusicSeconds() const = 0;
        /** @brief 이벤트 라이브러리를 올립니다. 이름은 경로이며 같은 경로면 바꿉니다. 못 읽거나 검사를 통과하지 못하면 false 입니다. */
        [[nodiscard]] virtual bool loadEvents( const AssetID& assetID ) = 0;
        /** @brief 이벤트 라이브러리를 내립니다. */
        virtual void unloadEvents( string_view path ) = 0;
        /** @brief 이벤트를 @p desc 의 자리(2D · 월드 위치 · 오브젝트 에미터)에서 냅니다. 엔진이 없으면 0 입니다. */
        virtual SoundPlayingID postEvent( const PostEventDesc& desc ) = 0;
        /** @brief @p object 의 소리 자리(에미터) 모두에 이 파라미터 값을 겁니다. 반복 소리(바람 · 마찰 · 엔진)의 크기 · 음높이를 게임 값이 움직입니다. */
        virtual void setObjectParameter( const GameObject& object, const hashed_string& name, float32 value ) = 0;
        /** @brief 전역 게임 파라미터(RTPC)를 겁니다. 라이브러리의 범위로 묶고 `_seekSpeed` 로 따라갑니다. 날씨 · 시간대처럼 자리 없는 값이 2D 소리를 움직입니다. */
        virtual void setParameter( const hashed_string& name, float32 value ) = 0;
        /** @brief 믹서 스냅숏(`*.audiomixer.xml` `_listSnapshot`)의 세기(0..1)를 겁니다. 0 이면 풉니다. 섬광탄의 이명 같은 게임 상태가 씁니다. */
        virtual void setSnapshotIntensity( const hashed_string& name, float32 intensity ) = 0;
        /** @brief 낸 소리를 멈춥니다. @p fadeSeconds 가 음수면 이벤트의 페이드입니다. 0 이나 끝난 번호는 아무 일도 하지 않습니다. */
        virtual void stop( SoundPlayingID playingID, Duration fadeSeconds ) = 0;
        /**
         * @brief 부른 쪽이 쥐는 소리 자리 하나를 @p position 에 두고 이벤트를 냅니다 — 끌림 · 구름 같은 반복 소리가 자리 · 파라미터를 프레임마다 옮긴다(`updateHeldEmitter`).
         * @details 언리얼 SpawnSoundAtLocation 이 돌려주는 오디오 컴포넌트 · Wwise 게임 오브젝트 자리다. 반드시 `releaseHeldEmitter` 로 놓는다. 엔진이 없으면 0 이다.
         *          `postEvent( PostEventDesc )` 와 따로 두는 까닭: 놓을 자리를 버리지 못하게 막는 [[nodiscard]] 는 함수에 붙어, 원샷 호출(돌려받은 값을 버린다)과 한 입구로 합치면 같이 걸 수 없다.
         */
        [[nodiscard]] virtual HeldEmitterID postEventHeld( const hashed_string& eventName, const float3& position, SoundPlayingID& outPlayingID ) = 0;
        /** @brief 쥔 자리를 @p position 으로 옮기고 그 자리의 파라미터 @p parameter 를 @p value 로 겁니다(이벤트 데이터가 파라미터를 음량 · 음높이 곡선으로 바꾼다). @p parameter 가 비면 자리만 옮깁니다. */
        virtual void updateHeldEmitter( HeldEmitterID emitterID, const float3& position, const hashed_string& parameter, float32 value ) = 0;
        /** @brief 쥔 자리의 소리 @p playingID 를 @p fadeSeconds 동안 줄여 멈추고 자리를 놓습니다. */
        virtual void releaseHeldEmitter( HeldEmitterID emitterID, SoundPlayingID playingID, Duration fadeSeconds ) = 0;

        SW_SUBSYSTEM_SLOT( ISoundPlayer, Optional, GameVisible );
    };
} // namespace sw
