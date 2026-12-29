/**
 * @file AudioMixerViewModel.h
 * @brief 오디오 믹서 창의 모델 — 게시된 버스 상태 읽기, 버스마다 천천히 내려가는 피크 표시 값(dB), 감시 값 게시(버스 · 음소거 · 솔로 수, 지켜볼 버스 볼륨),
 *        이벤트 이름 목록(엔진 · 라이브러리 세대가 바뀔 때만 다시 모으기) · 고른 이벤트. ImGui 를 모릅니다.
 * @details 패널(`AudioMixerPanel`)은 띠 · 미터 · 단추를 그리고 클립 경로 입력란만 든다 — 계층 · 인스펙터 `Model/` 과 같은 선이다(언리얼 Audio Mixer 의 버스 상태와 Slate 띠,
 *          유니티 Audio Mixer 창의 그룹 목록과 뷰가 나뉜 것과 같다). 볼륨 · 음소거 · 솔로를 고치는 일은 엔진 명령이라 패널이 바로 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Selection/ListSelection.h"

#include "Engine/Audio/AudioPublishedState.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AudioEngine;
    class AudioSubsystem;
} // namespace sw

namespace sw::editor
{
    /** @brief 믹서 창이 이번 프레임 그릴 수 있는지입니다(`AudioMixerViewModel::refresh`). */
    ENUM()
    enum class AudioMixerStatus : uint8
    {
        ServiceStopped, ///< 오디오 서비스가 돌지 않는다
        NoMixerGraph,   ///< 믹서 그래프를 아직 게시하지 않았다(버스 없음)
        Ready,
    };

    /**
     * @class AudioMixerViewModel
     * @brief 오디오 믹서 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class AudioMixerViewModel
    {
    public:
        /** @brief 감시 값이 읽는 지난 프레임의 값입니다. `AudioMixerViewModel` 이 들고 창은 닫혀도 남으므로 마지막 값도 남는다. */
        struct WatchValues
        {
            uint32  _busCount{ 0 };
            uint32  _mutedCount{ 0 };
            uint32  _soloCount{ 0 };
            float32 _watchedBusVolume{ -1.0f }; ///< 이름이 `gv_editorWatchBus` 인 버스의 사용자 볼륨(없으면 -1)
        };

        /** @brief 미터가 보이는 아래쪽 끝(dB)입니다. 이보다 작은 소리는 빈 칸으로 그린다. */
        static constexpr float32 kMeterFloorDb = -60.0f;

        AudioMixerViewModel();

        /**
         * @brief 오디오 엔진이 게시한 버스 상태와 이벤트 이름을 읽고, 피크 표시 값을 한 프레임만큼 내리고, 감시 값을 게시합니다. 패널이 그리기마다 맨 위에서 한 번 부릅니다.
         * @details 오디오 서비스는 여기(Model)서만 찾는다 — View 는 서비스 · 엔진에 닿지 않고 아래 명령만 부른다(MVVM 계약).
         */
        AudioMixerStatus              refresh();
        const vector<AudioBusStatus>& getBusStatuses() const { return _listBusStatus; }
        /** @brief 버스 @p busIndex 의 피크 표시 값(dB)입니다. 소리가 없으면 `kMeterFloorDb` 보다 작다. */
        float32 getHeldPeakDecibel( uint32 busIndex ) const;
        /** @brief 피크 표시 값 @p decibel 이 미터를 채우는 비율(0..1)입니다. */
        static float32 computeMeterFill( float32 decibel );

        const vector<hashed_string>& getEventNames() const { return _listEventName; }
        uint32                       getSelectedEvent() const { return static_cast<uint32>( _selectedEvent.get() ); }
        void                         selectEvent( uint32 eventIndex ) { _selectedEvent.select( static_cast<int32>( eventIndex ) ); }
        /** @brief 고른 이벤트를 한 번 보냅니다(Post Event). 이벤트가 없으면 아무것도 하지 않습니다. */
        void postSelectedEvent() const;
        /** @brief 클립 @p clipPath 를 한 번 재생합니다(Play Clip). 파일이 없으면 false 이고 엔진이 로그를 남긴다. */
        bool playClip( string_view clipPath ) const;
        /** @brief 버스 @p busIndex 의 사용자 볼륨(0..1, 옵션 메뉴 값)을 정합니다. */
        void setBusVolume( uint32 busIndex, float32 volume ) const;
        /** @brief 버스 @p busIndex 를 끄거나 켭니다(Mute). */
        void setBusMuted( uint32 busIndex, bool bMuted ) const;
        /** @brief 버스 @p busIndex 만(조상 · 자손과 함께) 듣거나 풉니다(Solo). */
        void setBusSolo( uint32 busIndex, bool bSolo ) const;

        /** @brief 감시 값이 읽는 지난 프레임의 값입니다. */
        const WatchValues& getWatchValues() const { return _watchValues; }

    private:
        /** @brief 오디오 서비스입니다. 에디터는 오디오를 짓는 구성이라 늘 있다(전용 서버 구성만 오디오를 짓지 않는다) — 없으면 멈춘다. Model 안에서만 쓴다. */
        static AudioSubsystem& getAudioSubsystem();
        /** @brief 버스 상태를 읽고 피크 표시 값 · 감시 값을 갱신합니다. 버스가 하나라도 있으면 true 입니다. */
        bool refreshBuses( AudioEngine& engine );
        /** @brief 엔진이나 이벤트 라이브러리 세대가 바뀌었으면 이벤트 이름을 다시 모읍니다(사전순). 고른 이벤트가 범위 밖이면 첫 이벤트로 둡니다. */
        void refreshEventNames();

    private:
        vector<AudioBusStatus> _listBusStatus;
        vector<float32>        _listHeldPeak;        ///< 버스마다 천천히 내려가는 피크 표시 값(선형)
        vector<hashed_string>  _listEventName;       ///< 이름 순. 엔진이나 라이브러리 세대가 바뀔 때만 다시 모은다
        const void*            _pEventNameEngine;    ///< `_listEventName` 을 모은 엔진의 표지(엔진이 새로 뜨면 세대가 다시 1 부터라 함께 본다, `AudioEventEditModel::collectEventNamesIfChanged`)
        uint32                 _eventNameGeneration; ///< `_listEventName` 을 모은 때의 `AudioEngine::getEventLibraryGeneration`
        ListSelection          _selectedEvent;
        WatchValues            _watchValues;
    };
} // namespace sw::editor
