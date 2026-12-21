/**
 * @file AudioMixer.h
 * @brief 믹서 그래프의 실행 상태입니다. 버스마다 입력 버퍼, 페이더, 음소거와 솔로, 센드를 가지고 블록 하나를 처리합니다.
 * @details `AudioMixerDef`(데이터)로 만들고, 오디오 스레드만 만진다. 블록은 다음 순서로 처리한다.
 *          `beginBlock` 을 호출하고, 보이스가 버스 입력에 더하고, `process` 가 처리 순서(보내는 쪽 먼저)대로 버스마다 페이더를 램프해 곱한다.
 *          그런 다음 센드 대상과 부모에 더하고 master 의 출력을 반환한다.
 *          페이더 게인 = 데이터 볼륨(dB) × 사용자 볼륨(설정 메뉴) × 스냅샷 오프셋(dB) × 음소거/솔로다.
 *          버스마다 채널 구성이 있다(`AudioBusDef::_channels`): 출력 레이아웃이거나 두 채널이다. 이펙트는 버스의 레이아웃으로 만들고, 채널 수가 다른 버스로 갈 때만 `accumulateBus` 가 바꾼다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioDownmix.h"
#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/DSP/AudioEffect.h"

namespace sw
{
    /**
     * @class AudioMixer
     * @brief 버스 그래프 하나입니다.
     */
    class SW_API AudioMixer
    {
    public:
        AudioMixer();
        ~AudioMixer();

        AudioMixer( const AudioMixer& )            = delete;
        AudioMixer& operator=( const AudioMixer& ) = delete;

        /**
         * @brief 데이터로 버스를 만듭니다. 데이터가 검사를 통과하지 못하면(이름이나 고리 문제) false 를 반환하고 그래프는 비어 있습니다.
         * @param layout 출력 채널 구성입니다(장치가 정합니다). `_channels` 가 `Output` 인 버스가 이 레이아웃이고, `Stereo` 인 버스는 두 채널입니다. 버스 입력은 여기서 채널 수만큼 한 번에 잡습니다.
         * @details 이펙트 종류가 버스의 레이아웃을 지원하지 않으면(종류 표의 지원 레이아웃) false 입니다(조용히 건너뛰지 않습니다).
         */
        [[nodiscard]] bool initialize( const AudioMixerDef& desc, AudioChannelLayout layout );

        /** @brief 블록을 시작합니다. 모든 버스 입력을 0 으로 비웁니다. */
        void beginBlock( uint32 frameCount );
        /**
         * @brief 처리 순서대로 버스를 처리하고 master 출력을 @p output(평면, 채널 수는 레이아웃과 같아야 합니다)에 씁니다. 프레임 수는 @p output 의 `_frameCount` 입니다.
         * @details 입력 버퍼는 처리 뒤에도 남지만 다음 `beginBlock` 이 비웁니다.
         */
        void process( const AudioBlockView& output );

        /** @brief 버스 수입니다. */
        uint32 getBusCount() const { return static_cast<uint32>( _listBusState.size() ); }
        /** @brief 이름의 버스 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findBusIndex( const hashed_string& name ) const;
        /** @brief 버스 이름입니다. */
        const hashed_string& getBusName( uint32 busIndex ) const { return _listBusState[busIndex]._name; }
        /** @brief 부모 버스의 번호입니다. master 는 비어 있습니다. */
        optional<uint32> getBusParentIndex( uint32 busIndex ) const { return _listBusState[busIndex]._parentIndex; }
        /** @brief 게임 일시정지 중에도 이 버스의 소리가 나는가입니다(`AudioBusDef::_bPlaysInGamePause` — 부모가 나면 자식도 난다). */
        bool shouldPlayInGamePause( uint32 busIndex ) const { return _listBusState[busIndex]._bPlaysInGamePause == SW_TRUE; }
        /** @brief 데이터 볼륨(dB)입니다. 사용자 볼륨 · 스냅샷 오프셋은 들어 있지 않습니다. */
        float32 getBusVolumeDb( uint32 busIndex ) const { return _listBusState[busIndex]._volumeDb; }
        /** @brief 버스의 입력 블록(평면, 이번 블록 길이, 채널 수는 `getBusLayout`)을 반환합니다. 보이스가 여기에 더합니다. */
        AudioBlockView getBusInput( uint32 busIndex ) { return _listBusState[busIndex]._input.makeView( _blockFrameCount ); }
        /** @brief 출력(master)의 채널 구성입니다. */
        AudioChannelLayout getChannelLayout() const { return _layout; }
        /** @brief 버스 하나의 채널 구성입니다(`AudioBusDef::_channels` 를 출력 레이아웃으로 푼 값). 보이스는 이 레이아웃으로 패닝합니다. */
        AudioChannelLayout getBusLayout( uint32 busIndex ) const { return _listBusState[busIndex]._layout; }
        /** @brief 데이터가 정한 보이스 상한과 들림 임계값을 반환합니다. */
        const AudioMixerDef& getDesc() const { return _desc; }

        /** @brief 사용자 볼륨(선형, [0, 1])을 정합니다. 설정 메뉴의 버스 볼륨입니다. */
        void setBusUserVolume( uint32 busIndex, float32 volume );
        /** @brief 사용자 볼륨입니다. */
        float32 getBusUserVolume( uint32 busIndex ) const { return _listBusState[busIndex]._userVolume; }
        /** @brief 음소거를 정합니다. */
        void setBusMuted( uint32 busIndex, bool bMuted );
        /** @brief 음소거 중인지입니다. */
        bool isBusMuted( uint32 busIndex ) const { return _listBusState[busIndex]._bMuted == SW_TRUE; }
        /** @brief 솔로를 정합니다. 하나라도 솔로면, 솔로 버스의 조상이나 자손이 아닌 버스는 소리를 내지 않습니다. */
        void setBusSolo( uint32 busIndex, bool bSolo );
        /** @brief 솔로인지입니다. */
        bool isBusSolo( uint32 busIndex ) const { return _listBusState[busIndex]._bSolo == SW_TRUE; }
        /** @brief 데이터 볼륨(dB) 위에 더하는 오프셋(dB)입니다. 스냅샷이 씁니다. */
        void setBusVolumeOffsetDb( uint32 busIndex, float32 offsetDb ) { _listBusState[busIndex]._volumeOffsetDb = offsetDb; }
        /** @brief 스냅샷 오프셋(dB)입니다. */
        float32 getBusVolumeOffsetDb( uint32 busIndex ) const { return _listBusState[busIndex]._volumeOffsetDb; }
        /** @brief 센드 레벨(dB)을 바꿉니다. 그 센드가 없으면 false 입니다. */
        bool setSendLevelDb( uint32 busIndex, uint32 targetBusIndex, float32 levelDb );
        /** @brief 센드의 목표 선형 레벨입니다. 그 센드가 없으면 0 입니다. */
        float32 getSendTargetGain( uint32 busIndex, uint32 targetBusIndex ) const;

        /** @brief 버스의 이펙트를 이름(`AudioEffectDef::getEffectName`)으로 찾습니다. 없으면 nullptr 입니다. */
        AudioEffect* findEffect( uint32 busIndex, const hashed_string& effectName ) const;

        /** @brief 이 블록에서 정한 버스 페이더 게인(선형)을 반환합니다. 데이터 × 사용자 × 스냅샷 × 음소거/솔로입니다. */
        float32 computeBusGain( uint32 busIndex ) const;
        /** @brief 마지막 블록의 버스 출력 피크(절댓값 최대)입니다. */
        float32 getBusPeak( uint32 busIndex ) const { return _listBusState[busIndex]._peak; }
        /** @brief 사이드체인 덕이 지금 이 버스에 거는 눌림(dB, 0 이하)입니다. */
        float32 getBusDuckDb( uint32 busIndex ) const { return _listBusState[busIndex]._duckDb; }

    private:
        /** @brief 덕 소스 버스의 지난 블록 피크로 눌림 양을 한 블록만큼 옮깁니다. */
        void updateDucking( uint32 blockFrames );
        /** @brief 솔로가 걸린 버스가 있으면, 각 버스가 솔로 경로 위에 있는지 다시 셉니다. */
        void refreshSoloPaths();
        /**
         * @brief 버스 @p sourceIndex 의 블록 @p source 를 버스 @p targetIndex 의 입력에 게인을 @p startGain 에서 @p targetGain 으로 램프하며 더합니다.
         * @details 채널 수가 같으면 채널끼리, 두 채널 → 넓은 쪽은 FL FR 에, 넓은 쪽 → 두 채널은 소스 버스의 다운믹스 행렬로 더한다.
         */
        void accumulateBus( uint32 sourceIndex, const AudioBlockView& source, uint32 targetIndex, float32 startGain, float32 targetGain );

    private:
        /** @brief 센드 하나의 실행 상태입니다. */
        struct Send
        {
            uint32  _targetIndex{ 0 };
            float32 _targetGain{ 1.0f }; ///< 목표 선형 레벨이다(dB 를 받을 때 한 번 바꾼다 — 블록마다 pow 를 돌리지 않는다).
            float32 _gain{ 1.0f };       ///< 지금 램프 중인 선형 레벨이다.
            bool    _bPreFader{ false };
        };

        /** @brief 사이드체인 덕 하나의 실행 상태입니다. */
        struct Duck
        {
            uint32   _sourceIndex{ 0 };
            float32  _thresholdDb{ 0.0f };
            float32  _depthDb{ 0.0f };
            Duration _attack{};
            Duration _release{};
            float32  _currentDb{ 0.0f }; ///< 지금 눌림(0 이하)
        };

        /** @brief 버스 하나의 실행 상태입니다. */
        struct Bus
        {
            AudioBlockBuffer                _input{};
            vector<Send>                    _listSend{};
            vector<Duck>                    _listDuck{};
            vector<unique_ptr<AudioEffect>> _listEffect{};
            hashed_string                   _name{};
            AudioDownmix                    _downmix{};     ///< 3 채널 이상인 버스가 두 채널 버스로 갈 때의 행렬이다(두 채널 버스는 비어 있다).
            optional<uint32>                _parentIndex{}; ///< 부모 버스(master 는 비어 있다)
            float32                         _volumeDb{ 0.0f };
            float32                         _volumeOffsetDb{ 0.0f };
            float32                         _duckDb{ 0.0f }; ///< 덕들 가운데 가장 깊은 눌림(dB, 0 이하)
            float32                         _userVolume{ 1.0f };
            float32                         _gain{ 0.0f }; ///< 지난 블록 끝의 페이더 게인(램프 시작점)
            float32                         _peak{ 0.0f };
            AudioChannelLayout              _layout{ AudioChannelLayout::Stereo }; ///< 버스 입력의 채널 구성이다(`initialize` 가 데이터와 출력으로 정한다).
            uint8                           _bMuted            : 1;
            uint8                           _bSolo             : 1;
            uint8                           _bAudible          : 1; ///< 솔로 규칙에 따라 소리를 내도 되는지 나타낸다.
            uint8                           _bFirstBlock       : 1; ///< 처음 처리하는 블록이다. 게인을 램프하지 않고 바로 적용한다.
            uint8                           _bPlaysInGamePause : 1; ///< 게임 일시정지 중에도 난다(부모까지 본 값).
            [[maybe_unused]] uint8          _reservedBus       : 3;

            Bus()
                : _bMuted{ SW_FALSE }
                , _bSolo{ SW_FALSE }
                , _bAudible{ SW_TRUE }
                , _bFirstBlock{ SW_TRUE }
                , _bPlaysInGamePause{ SW_FALSE }
                , _reservedBus{ 0 }
            {
            }
        };

        AudioMixerDef      _desc;            /**< 만든 데이터입니다. 엔진이 보이스 상한과 임계값을 읽습니다. */
        vector<Bus>        _listBusState;    /**< 버스입니다(데이터 순서). */
        vector<uint32>     _listOrder;       /**< 처리 순서입니다. */
        uint32             _masterIndex;     /**< master 버스 번호입니다. */
        uint32             _blockFrameCount; /**< 이번 블록 길이입니다. */
        AudioChannelLayout _layout;          /**< 버스 입력과 출력의 채널 구성입니다. */
    };
} // namespace sw
