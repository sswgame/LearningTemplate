/**
 * @file GameFramework/Runtime/Foundation/Presentation/GameSound.h
 * @brief 게임 코드가 소리를 내는 한 줄 함수를 정의합니다.
 * @details 소리 창구(엔진 서비스 `ISoundPlayer`)가 없는 구성(전용 서버 — 오디오를 짓지 않는다, 헤드리스 하네스)에서는 조용히 false 나 0 을 반환한다.
 *          공유 게임 코드는 오디오 헤더를 읽지 않는다 — 오디오 엔진에 닿는 일은 오디오 폴더의 창구 구현(`AudioSoundPlayer`)이 한다(엔진 · 게임이 같은 창구 한 벌).
 *          소리는 이벤트 이름으로 낸다(`postEvent`, `postEventAt`). 무슨 클립을 어떻게 낼지는 게임의 이벤트 라이브러리(`*.audioevents.xml`)가 정한다.
 *          오브젝트에 붙어 따라 움직이거나 반복하는 소리는 `AudioEmitterComponent` 를 쓴다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Presentation/ISoundPlayer.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    /**
     * @struct GameSound
     * @brief 소리 창구(`ISoundPlayer`)를 게임 범위에서 찾고 널을 거르는 일을 게임마다 다시 쓰지 않도록 모은 것입니다.
     */
    struct SW_GF_API GameSound
    {
        /** @brief 효과음 클립 하나를 비동기로 냅니다. 에셋 경로는 `game/<게임>/sounds/x.ogg` 형식이며, 버스가 비면 sfx 입니다. */
        static bool play( const AssetID& assetID, const hashed_string& bus = hashed_string{} );
        /** @brief 배경 음악을 바꿉니다. */
        static bool playMusic( const AssetID& assetID );
        /** @brief 적응형 음악을 시작 구간부터 냅니다(`ISoundPlayer::playAdaptiveMusic`). 창구가 없으면 false 입니다. */
        [[nodiscard]] static bool playAdaptiveMusic( const AssetID& assetID );
        /** @brief 나고 있는 음악을 멈춥니다. */
        static void stopMusic();
        /** @brief 나고 있는 음악을 구간 시계와 함께 멈추거나 이어 냅니다(`ISoundPlayer::setMusicPaused`). */
        static void setMusicPaused( bool bPaused );
        /** @brief 적응형 음악의 지금 구간 시각(초)입니다(`ISoundPlayer::findMusicSeconds`). 창구 · 나는 음악이 없으면 nullopt 입니다. */
        static optional<float32> findMusicSeconds();

        /**
         * @brief 이벤트 라이브러리를 올립니다. 이름은 경로이며, 같은 경로면 바꿉니다. 게임 초기화에서 부릅니다.
         * @return 파일을 못 읽거나, 검사나 그래프 대조를 통과하지 못하면 false 이다. 오디오 서비스가 없으면 할 일이 없으므로 true 이다.
         */
        [[nodiscard]] static bool loadEvents( const AssetID& assetID );
        /** @brief 이벤트 라이브러리를 내립니다. 게임을 종료하거나 모듈을 내릴 때 부릅니다. */
        static void unloadEvents( string_view path );
        /** @brief 이벤트를 2D(공간화 없음)로 냅니다. UI 와 플레이어 자신의 소리에 씁니다. */
        static SoundPlayingID postEvent( const hashed_string& eventName );
        /**
         * @brief 이벤트를 월드 위치 하나에서 냅니다. 따라 움직이지 않는 원샷이며 폭발, 착탄, 죽음에 씁니다.
         * @details 한 번 쓰는 에미터를 만들어 그 위치에 두고, 소리가 끝나면 엔진이 지운다.
         */
        static SoundPlayingID postEventAt( const hashed_string& eventName, const float3& position );
        // 이벤트 이름은 데이터 칸(PROPERTY · 카탈로그의 hashed_string)에서만 받는다. 글을 바로 넘기면 소리 이름이 코드에 박혀 다시 지어야 바뀐다.
        static SoundPlayingID postEvent( const utf8* pEventName )                            = delete;
        static SoundPlayingID postEvent( string_view eventName )                             = delete;
        static SoundPlayingID postEvent( const string& eventName )                           = delete;
        static SoundPlayingID postEventAt( const utf8* pEventName, const float3& position )  = delete;
        static SoundPlayingID postEventAt( string_view eventName, const float3& position )   = delete;
        static SoundPlayingID postEventAt( const string& eventName, const float3& position ) = delete;
        /**
         * @brief @p object 에 붙은 소리 자리(에미터) 모두에 파라미터 값을 겁니다. 반복 소리(탈것의 바람 · 마찰음)를 게임 값으로 움직입니다(언리얼 `SetFloatParameter` · Wwise RTPC 의 게임 오브젝트 범위).
         * @details 게임 스레드에서 부른다. 창구가 없으면(전용 서버 · 헤드리스) 아무것도 하지 않는다.
         */
        static void setObjectParameter( const GameObject& object, const hashed_string& name, float32 value );
        /** @brief 전역 파라미터(RTPC) 값을 겁니다 — 날씨처럼 자리 없는 값이 2D 반복 소리를 움직입니다. 게임 스레드에서 부릅니다. */
        static void setParameter( const hashed_string& name, float32 value );
        /** @brief 낸 소리를 멈춥니다. @p fadeSeconds 가 음수면 이벤트의 페이드입니다. */
        static void stop( SoundPlayingID playingID, float32 fadeSeconds );
    };
} // namespace sw

namespace sw
{
    /**
     * @class GameSoundQueue
     * @brief 틱 안(워커)에서 낼 소리를 모았다가, 틱 뒤 게임 스레드에서 쌓은 순서대로 냅니다. 오디오는 게임 스레드에서만 부릅니다.
     * @details 이벤트 이름은 씬 · 카탈로그 데이터의 소리 칸(hashed_string)으로만 받고, 글 서명은 지웠다.
     *          언리얼은 게임 스레드에서 바로 내지만, 여기서는 컴포넌트 틱이 워커에서 돈다.
     */
    class SW_GF_API GameSoundQueue
    {
    public:
        GameSoundQueue();

        /** @brief 효과음 클립(에셋 경로, `GameSound::play`)을 쌓습니다. 빈 이름은 단언으로 막습니다. */
        void queueClip( const hashed_string& path );
        /**
         * @brief 이벤트(2D, `GameSound::postEvent`)를 쌓습니다. 빈 이름은 소리 없음이라 쌓지 않습니다.
         * @details 소리 칸의 빈 값은 데이터가 정한 소리 없음이다(사건별 소리 표 `EnumArray<사건 종류, hashed_string>` 의 빈 칸). 거르기를 이 한 곳에 두어 부르는 쪽은 칸을 그대로 넘긴다
         *          (언리얼 `PlaySound2D` 가 빈 소리를 말없이 건너뛰는 계약과 같다).
         */
        void queueEvent( const hashed_string& eventName );
        /** @brief 이벤트를 월드 위치 하나에서 내도록(`GameSound::postEventAt`) 쌓습니다. 빈 이름은 `queueEvent` 처럼 쌓지 않습니다. */
        void queueEventAt( const hashed_string& eventName, const float3& position );
        // 이벤트 이름은 데이터 칸에서만 받는다(`GameSound::postEvent` 와 같은 까닭). 테스트는 `hashed_string( "..." )` 으로 넘긴다.
        void queueEvent( const utf8* pEventName )                            = delete;
        void queueEvent( string_view eventName )                             = delete;
        void queueEvent( const string& eventName )                           = delete;
        void queueEventAt( const utf8* pEventName, const float3& position )  = delete;
        void queueEventAt( string_view eventName, const float3& position )   = delete;
        void queueEventAt( const string& eventName, const float3& position ) = delete;

        /** @brief 쌓인 소리를 쌓은 순서대로 내고 비웁니다. 게임 스레드(틱 밖이나 틱 뒤 큐)에서만 부릅니다. */
        void playAll();
        /** @brief 내지 않고 버립니다. 복원하거나 걷을 때 씁니다. */
        void clear() { _listEntry.clear(); }
        bool isEmpty() const { return _listEntry.empty(); }

    private:
        /** @brief 소리 하나를 내는 방식입니다. */
        enum class Kind : uint8
        {
            Clip,
            Event,
            EventAt
        };

        /** @brief 쌓인 소리 하나입니다. */
        struct Entry
        {
            float3        _position{};
            hashed_string _name;
            Kind          _kind{ Kind::Clip };
        };

        vector<Entry> _listEntry;
    };
} // namespace sw
