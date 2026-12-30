#include "pch.h"

#include "Editor/Panels/Asset/Audio/Model/AudioMixerViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Asset/Audio/Model/AudioEventEditModel.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Data/Content/AssetID.h"

namespace sw::editor
{
    /** @brief 감시 값 `Editor.AudioMixerBusVolume` 이 볼 버스 이름입니다. 시나리오가 `<Variable>` 로 정합니다. */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchBus, "master", "감시 값 Editor.AudioMixerBusVolume 이 볼 믹서 버스 이름 (시나리오용)" );

    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAudioMixerField{};
        template <>
        constexpr PrivateField<&AudioSubsystem::_bMixerToolEdited> kAudioMixerField<struct ToolEdited>{};
        template <>
        constexpr PrivateField<&AudioSubsystem::_appliedMixerRevision> kAudioMixerField<struct AppliedRevision>{};

        /** @brief 프레임마다 피크 표시 값에 곱하는 감쇠입니다(60 fps 에서 약 0.3 초에 반으로). */
        constexpr float32 kPeakDecayPerFrame = 0.96f;

        /** @brief 선형 피크를 dB 로 바꿉니다. 0 이면 바닥 아래 값입니다. */
        float32 toDecibel( float32 linear )
        {
            return linear > MathUtil::kEpsilon ? AudioMath::kAmplitudeDbScale * ::log10f( linear ) : AudioMixerViewModel::kMeterFloorDb - 1.0f;
        }

        /**
         * @brief 버스 사용자 상태를 도구 상태로 바꾼다고 적고, 바로 걸 엔진을 돌려줍니다. 사용자 설정 칸(`AudioSubsystem::setBusVolume` · `setMute`)은 건드리지 않는다.
         * @details 도구 상태라 자동화 단계 사이에 지워지고, 다음 `AudioSubsystem::update` 가 사용자 설정 값으로 믹서를 다시 건다. 설정 칸에 쓰면 `UserSettingsSubsystem::restoreScenarioBaseline` 이
         *          설정 값이 그대로라 다시 걸지 않아 다음 단계로 샜다.
         */
        AudioEngine& editToolMix( AudioSubsystem& audio )
        {
            ToolState<bool>& bToolEdited = kAudioMixerField<ToolEdited>.edit( audio );
            bToolEdited.set( true );
            kAudioMixerField<AppliedRevision>.edit( audio ) = bToolEdited.getRevision(); // 부르는 쪽이 엔진에 바로 건다
            return audio.getEngine();
        }
    } // namespace

    AudioMixerViewModel::AudioMixerViewModel()
        : _listBusStatus{}
        , _listHeldPeak{}
        , _listEventName{}
        , _pEventNameEngine{ nullptr }
        , _eventNameGeneration{ 0 }
        , _selectedEvent{}
        , _watchValues{}
    {
        _selectedEvent.select( 0 ); // 이벤트가 오기 전에도 첫 항목이다
    }

    bool AudioMixerViewModel::refreshBuses( AudioEngine& engine )
    {
        engine.getBusStatuses( _listBusStatus );
        if ( _listBusStatus.empty() )
        {
            _watchValues = WatchValues{}; // 지난 버스 값이 감시에 남지 않는다
            return false;
        }
        if ( _listHeldPeak.size() != _listBusStatus.size() )
            _listHeldPeak.assign( _listBusStatus.size(), 0.0f );

        _watchValues           = WatchValues{};
        _watchValues._busCount = static_cast<uint32>( _listBusStatus.size() );
        const hashed_string watchedBus{ gv_editorWatchBus.get().c_str() }; // 변수 읽기(잠금 · 글 사본)와 해시는 버스마다가 아니라 프레임에 한 번
        for ( size_t busIndex = 0; busIndex < _listBusStatus.size(); ++busIndex )
        {
            const AudioBusStatus& status = _listBusStatus[busIndex];
            _listHeldPeak[busIndex]      = MathUtil::max( status._peak, _listHeldPeak[busIndex] * kPeakDecayPerFrame );
            _watchValues._mutedCount += status._bMuted ? 1u : 0u;
            _watchValues._soloCount += status._bSolo ? 1u : 0u;
            if ( status._name == watchedBus )
                _watchValues._watchedBusVolume = status._userVolume;
        }
        return true;
    }

    float32 AudioMixerViewModel::getHeldPeakDecibel( uint32 busIndex ) const
    {
        return toDecibel( _listHeldPeak[busIndex] );
    }

    float32 AudioMixerViewModel::computeMeterFill( float32 decibel )
    {
        return MathUtil::clamp( ( decibel - kMeterFloorDb ) / -kMeterFloorDb, 0.0f, 1.0f );
    }

    void AudioMixerViewModel::refreshEventNames()
    {
        // 엔진 · 라이브러리 세대를 보고 다시 모으는 규칙은 오디오 이벤트 창과 하나다. 라이브러리 로드 순서는 정해져 있지 않으므로 사전순으로 보인다.
        if ( AudioEventEditModel::collectEventNamesIfChanged( _pEventNameEngine, _eventNameGeneration, _listEventName ) )
            VectorUtil::sort( _listEventName, HashedStringLexicalLess{} );
        if ( _selectedEvent.isActiveInRange( _listEventName.size() ) == false )
            _selectedEvent.select( 0 );
    }

    AudioMixerStatus AudioMixerViewModel::refresh()
    {
        AudioSubsystem& audio = getAudioSubsystem();
        if ( audio.isInitialized() == false )
            return AudioMixerStatus::ServiceStopped;
        if ( refreshBuses( audio.getEngine() ) == false )
            return AudioMixerStatus::NoMixerGraph;
        refreshEventNames();
        return AudioMixerStatus::Ready;
    }

    void AudioMixerViewModel::postSelectedEvent() const
    {
        if ( _selectedEvent.isActiveInRange( _listEventName.size() ) == false )
            return;
        (void)getAudioSubsystem().getEngine().postEvent( _listEventName[static_cast<size_t>( _selectedEvent.get() )] ); // 재생 id 는 쓰지 않는다 — 끝나면 저절로 멈춘다
    }

    bool AudioMixerViewModel::playClip( string_view clipPath ) const
    {
        return getAudioSubsystem().play( AssetID{ clipPath } ).isValid();
    }

    void AudioMixerViewModel::setBusVolume( uint32 busIndex, float32 volume ) const
    {
        if ( busIndex < _listBusStatus.size() )
            editToolMix( getAudioSubsystem() ).setBusUserVolume( _listBusStatus[busIndex]._name, MathUtil::clamp( volume, 0.0f, 1.0f ) );
    }

    void AudioMixerViewModel::setBusMuted( uint32 busIndex, bool bMuted ) const
    {
        if ( busIndex < _listBusStatus.size() )
            editToolMix( getAudioSubsystem() ).setBusMuted( _listBusStatus[busIndex]._name, bMuted );
    }

    void AudioMixerViewModel::setBusSolo( uint32 busIndex, bool bSolo ) const
    {
        if ( busIndex < _listBusStatus.size() )
            editToolMix( getAudioSubsystem() ).setBusSolo( _listBusStatus[busIndex]._name, bSolo );
    }

    AudioSubsystem& AudioMixerViewModel::getAudioSubsystem()
    {
        return editor::EditorSubsystem::getSubsystem<AudioSubsystem>();
    }
} // namespace sw::editor
