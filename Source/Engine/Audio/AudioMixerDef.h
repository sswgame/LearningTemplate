/**
 * @file AudioMixerDef.h
 * @brief 믹서 그래프 데이터입니다(`*.audiomixer.xml`). 버스(서브믹스)의 계층, 볼륨, 음소거, 솔로, 센드를 담습니다.
 * @details 언리얼의 서브믹스, Wwise 의 버스 계층, FMOD 의 그룹 버스에 해당한다. 루트는 `master` 하나이고, 모든 버스는 부모를 이름으로 적는다.
 *          센드는 같은 신호를 다른 버스(리버브 같은 이펙트 리턴 버스)에도 보낸다. 부모나 센드가 고리를 만들면 읽을 때 오류다.
 *          엔진의 기본 그래프는 `engine/audio/default.audiomixer.xml` 이다. 사용자 설정의 버스 볼륨(`audio.busVolume`)은 그 이름으로 버스를 찾는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/AudioSpatializer.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/DataPath.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /**
     * @brief 버스 하나의 채널 구성입니다. Wwise 버스의 Channel Configuration, 언리얼 서브믹스의 채널 형식에 해당합니다.
     * @details `Output` 은 장치 협상이 정한 출력 레이아웃을 그대로 쓰는 선언된 모드다(믹서 그래프는 채널 중립). `Stereo` 는 출력이 5.1 · 7.1 · 헤드폰이어도 두 채널(FL FR)로 처리한다 —
     *          UI 처럼 앞 두 채널에만 나는 소리의 버스와, 채널 수에 비례하는 이펙트(리버브)의 비용을 줄이는 리턴 버스가 쓴다. 바이노럴 출력에서도 HRTF 를 걸지 않는다.
     *          채널 수가 다른 버스로 갈 때(부모 · 센드) 두 채널 → 넓은 쪽은 FL FR 에 더하고, 넓은 쪽 → 두 채널은 ITU-R BS.775 다운믹스(`AudioDownmix`, LFE 버림)다.
     *          master 는 장치로 나가므로 `Output` 이어야 한다(검사 오류).
     */
    ENUM()
    enum class AudioBusChannels : uint8
    {
        Output = 0, ///< 출력 레이아웃(장치 · `audio.speakerMode`)과 같다.
        Stereo,     ///< 출력과 상관없이 두 채널(FL FR)이다.
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 버스 하나에서 다른 버스로 보내는 센드입니다. Wwise 의 aux send, 언리얼의 submix send 에 해당합니다.
     * @code
     *     <AudioSendDef _bus="reverb" _levelDb="-12" />
     * @endcode
     */
    REFLECT()
    struct SW_API AudioSendDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Bus that receives the send" )
        hashed_string _bus{};
        PROPERTY( Tooltip = "Send level", Meta = "Units=dB" )
        float32 _levelDb{ 0.0f };
        PROPERTY( Tooltip = "Send before the bus fader (volume, mute) instead of after it" )
        bool _bPreFader{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief 이펙트 파라미터 값 하나입니다(이름은 이펙트 종류가 서술한 이름). */
    REFLECT()
    struct SW_API AudioEffectParameterDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Parameter name the effect type declares (frequencyHz, thresholdDb, roomSize ...)" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Value; clamped to the parameter range" )
        float32 _value{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 버스의 이펙트 하나입니다. 종류는 `AudioEffectRegistry` 의 이름이고, 적지 않은 파라미터는 종류의 기본값입니다.
     * @code
     *     <AudioEffectDef _type="Compressor" _name="Glue">
     *         <_listParameter><AudioEffectParameterDef _name="thresholdDb" _value="-18" /></_listParameter>
     *     </AudioEffectDef>
     *     <AudioEffectDef _type="ConvolutionReverb" _impulse="game/mygame/audio/hall_ir.wav" />
     * @endcode
     * @details 컨볼루션 리버브는 임펄스 응답 클립(`_impulse`)이 필수다. 없으면 믹서 에셋을 읽을 때(`validate`) 오류로 멈추고, 읽지 못하면 믹서를 만들 때 멈춘다.
     *          열쇠 칸을 두지 않았다 — 이름이 비면 종류 이름을 쓰는 규칙이라 열쇠가 비는 원소가 있다. 믹서 변형이 버스의 `_listEffect` 를 적으면 통째로 바뀐다(이펙트는 순서가 곧 의미이기도 하다).
     */
    REFLECT()
    struct SW_API AudioEffectDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Effect type: LowPass, HighPass, BandPass, Peaking, LowShelf, HighShelf, Compressor, Limiter, Reverb, Delay, ConvolutionReverb" )
        hashed_string _type{};
        PROPERTY( Tooltip = "Name snapshots use to reach this effect; empty means the type name" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Parameter values" )
        vector<AudioEffectParameterDef> _listParameter{};
        PROPERTY( Tooltip = "Impulse response clip (ConvolutionReverb only; mono or stereo, up to 3 s)" )
        DataPath _impulse;

        /** @brief 스냅샷이 찾는 이름입니다(비었으면 종류 이름). */
        const hashed_string& getEffectName() const { return _name.empty() ? _type : _name; }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 사이드체인 덕킹 하나입니다. 다른 버스의 출력이 임계값을 넘으면 이 버스를 눌러 줍니다(대사가 나올 때 음악 낮추기).
     *        Wwise 의 Auto-Ducking, 언리얼 서브믹스의 Ducking 에 해당합니다.
     * @details 눌림은 눌리는 버스(이 버스)에 적고, 신호는 지난 블록의 소스 버스 피크(페이더 뒤)입니다. 한 블록(약 5 ms) 늦지만 처리 순서에 제약이 없습니다.
     *          눌림 양은 임계값을 넘으면 `_depthDb`, 아니면 0 으로 정하고 `_attackSeconds` · `_releaseSeconds` 로 dB 축에서 따라갑니다.
     *          덕이 여럿이면 가장 깊은 것을 씁니다(합치지 않음).
     * @code
     *     <AudioBusDef _name="music" _parent="master">
     *         <_listDuck><AudioDuckDef _sourceBus="voice" _thresholdDb="-40" _depthDb="-9" /></_listDuck>
     *     </AudioBusDef>
     * @endcode
     */
    REFLECT()
    struct SW_API AudioDuckDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Bus whose output level ducks this bus (dialogue ducks music)" )
        hashed_string _sourceBus{};
        PROPERTY( Tooltip = "Source level above which the duck engages", Meta = "Units=dB" )
        float32 _thresholdDb{ -40.0f };
        PROPERTY( Max = 0.0, Tooltip = "Fader offset of this bus at full duck", Meta = "Units=dB" )
        float32 _depthDb{ -9.0f };
        PROPERTY( Min = 0.0, Tooltip = "Time to reach the full duck", Units = s )
        Duration _attackSeconds{ Duration::fromMilliseconds( 50 ) };
        PROPERTY( Min = 0.0, Tooltip = "Time to come back once the source falls quiet", Units = s )
        Duration _releaseSeconds{ Duration::fromMilliseconds( 500 ) };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 버스(서브믹스) 하나입니다. 입력은 이 버스로 보낸 보이스, 자식 버스, 센드의 합이며, 이펙트 체인을 지나 페이더를 거친 뒤 부모로 갑니다.
     * @code
     *     <AudioBusDef _name="sfx" _parent="master" _volumeDb="0">
     *         <_listSend><AudioSendDef _bus="reverb" _levelDb="-12" /></_listSend>
     *     </AudioBusDef>
     *     <AudioBusDef _name="ui" _parent="master" _channels="Stereo" />
     * @endcode
     */
    REFLECT()
    struct SW_API AudioBusDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Bus name (sounds and settings pick the bus by it)" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Parent bus; only the master bus has none" )
        hashed_string _parent{};
        PROPERTY( Tooltip = "Sends to other buses (effect returns)" )
        vector<AudioSendDef> _listSend{};
        PROPERTY( Tooltip = "Insert effects, in order, before the sends and the fader" )
        vector<AudioEffectDef> _listEffect{};
        PROPERTY( Tooltip = "Sidechain ducks: other buses whose output presses this bus down" )
        vector<AudioDuckDef> _listDuck{};
        PROPERTY( Tooltip = "Bus fader", Meta = "Units=dB" )
        float32 _volumeDb{ 0.0f };
        PROPERTY( Tooltip = "Channels the bus mixes in: the output layout, or always stereo (front pair; folds down from wider buses)" )
        AudioBusChannels _channels{ AudioBusChannels::Output };
        PROPERTY( Tooltip = "Starts muted" )
        bool _bMuted{ SW_FALSE };
        PROPERTY( Tooltip = "Starts soloed (every bus that is not on a soloed path goes silent)" )
        bool _bSolo{ false };
        /// 게임 일시정지 동안 이 버스(와 자식 버스)의 소리가 계속 나는가입니다. 언리얼 bIsUISound · 유니티 AudioSource.ignoreListenerPause 자리이고, 소리마다가 아니라 버스가 정합니다.
        PROPERTY( Tooltip = "Keeps playing while the game is paused (menus, music); other buses stand still where they are. Child buses follow a parent that plays in pause" )
        bool _bPlaysInGamePause{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief 스냅샷이 버스 페이더에 더하는 오프셋입니다. */
    REFLECT()
    struct SW_API AudioSnapshotBusDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Bus name" )
        hashed_string _bus{};
        PROPERTY( Tooltip = "Fader offset at full intensity (intensities add in dB)", Meta = "Units=dB" )
        float32 _volumeDb{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 스냅샷이 바꾸는 센드 레벨입니다. */
    REFLECT()
    struct SW_API AudioSnapshotSendDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Sending bus" )
        hashed_string _bus{};
        PROPERTY( Tooltip = "Receiving bus (the send must exist in the graph)" )
        hashed_string _target{};
        PROPERTY( Tooltip = "Send level at full intensity", Meta = "Units=dB" )
        float32 _levelDb{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 스냅샷이 바꾸는 이펙트 파라미터입니다. */
    REFLECT()
    struct SW_API AudioSnapshotEffectDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Bus that holds the effect" )
        hashed_string _bus{};
        PROPERTY( Tooltip = "Effect name on that bus (its _name, or its type when unnamed)" )
        hashed_string _effect{};
        PROPERTY( Tooltip = "Parameter name" )
        hashed_string _parameter{};
        PROPERTY( Tooltip = "Value at full intensity (frequencies blend on a log scale)" )
        float32 _value{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 믹스 스냅샷 하나입니다. Wwise 의 State/Mix, FMOD 의 Snapshot, 언리얼의 Sound Mix 에 해당합니다. 켜면 세기가 0 에서 1 로 올라오고, 끄면 1 에서 0 으로 내려갑니다.
     * @details 세기는 시간(`startSnapshot`, `stopSnapshot`)이나 게임 값(`setSnapshotIntensity`, 예: 리버브 존의 경계 블렌드)이 정한다.
     *          버스 오프셋은 세기 × dB 를 더하고, 센드와 이펙트 파라미터는 켠 순서대로 현재 값에서 스냅샷 값으로 세기만큼 보간한다.
     * @code
     *     <AudioSnapshotDef _name="Underwater" _fadeInSeconds="0.3" _fadeOutSeconds="0.6">
     *         <_listEffectParameter><AudioSnapshotEffectDef _bus="master" _effect="Muffle" _parameter="frequencyHz" _value="600" /></_listEffectParameter>
     *     </AudioSnapshotDef>
     * @endcode
     */
    REFLECT()
    struct SW_API AudioSnapshotDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Snapshot name" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Bus fader offsets" )
        vector<AudioSnapshotBusDef> _listBusVolume{};
        PROPERTY( Tooltip = "Send levels" )
        vector<AudioSnapshotSendDef> _listSend{};
        PROPERTY( Tooltip = "Effect parameters" )
        vector<AudioSnapshotEffectDef> _listEffectParameter{};
        PROPERTY( Min = 0.0, Tooltip = "Time to reach full intensity", Units = s )
        Duration _fadeInSeconds{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0.0, Tooltip = "Time to fall back to zero", Units = s )
        Duration _fadeOutSeconds{ Duration::fromMilliseconds( 500 ) };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 믹서 그래프 하나입니다. 버스 목록과 보이스 상한을 담습니다.
     * @details 버스 이름은 겹치지 않아야 하고, `master` 가 유일한 루트여야 한다. 부모와 센드 대상은 테이블에 있는 이름이어야 하며, 부모와 센드가 고리를 만들면 안 된다.
     *          어긋나면 오류를 남기고 읽기가 실패한다.
     *          루트의 `_base="<부모 믹서>"` 는 그래프를 물려받고 버스 · 감쇠 · 스냅샷을 이름으로 합친다(언리얼 서브믹스 프리셋 자리, `docs/agents/DataInheritance.md`). 검사는 합친 결과에 걸린다.
     */
    REFLECT()
    struct SW_API AudioMixerDef : public ReflectedXMLAsset<AudioMixerDef>
    {
        REFLECT_BODY();
        /** @brief 믹서 그래프 파일의 접미사입니다. 에디터 종류 등록(`Editor/AssetTypeActions`)이 이 값을 씁니다. */
        static constexpr string_view kExtension = ".audiomixer.xml";
        /** @brief 엔진이 아는 버스 이름입니다. 기본 그래프가 이 이름들을 듭니다. */
        static constexpr utf8 kBusMaster[]  = "master";
        static constexpr utf8 kBusMusic[]   = "music";
        static constexpr utf8 kBusSFX[]     = "sfx";
        static constexpr utf8 kBusVoice[]   = "voice";
        static constexpr utf8 kBusAmbient[] = "ambient";
        static constexpr utf8 kBusUI[]      = "ui";
        static constexpr utf8 kBusReverb[]  = "reverb";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AudioMixerDef.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDef kAssetType{ "AudioMixerDef", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        PROPERTY( Tooltip = "Buses (submixes); the master bus is the only root" )
        vector<AudioBusDef> _listBus{};
        PROPERTY( Tooltip = "Distance attenuation presets every sound can pick by name" )
        vector<AudioAttenuationDef> _listAttenuation{};
        PROPERTY( Tooltip = "How occlusion (0..1) turns into volume and low-pass" )
        AudioOcclusionDef _occlusion{};
        PROPERTY( Tooltip = "Split screen: measure each sound from the loudest listener, or sum every listener by power" )
        AudioListenerMixMode _listenerMix{ AudioListenerMixMode::Loudest };
        PROPERTY( Tooltip = "Mix snapshots (bus, send and effect parameter sets blended over time)" )
        vector<AudioSnapshotDef> _listSnapshot{};
        PROPERTY( Min = 1, Tooltip = "Most voices alive at once (real and virtual)" )
        uint32 _maxVoiceCount{ 256 };
        PROPERTY( Min = 1, Tooltip = "Most voices mixed at once; the quietest lowest-priority rest go virtual" )
        uint32 _maxRealVoiceCount{ 64 };
        PROPERTY( Tooltip = "A voice quieter than this is inaudible and goes virtual", Meta = "Units=dB" )
        float32 _inaudibleDb{ -60.0f };
        /** @brief 풀이 차서 들리던 보이스를 뺏을 때 그 보이스를 줄이는 시간(초)입니다. 0 이면 바로 끊는다(클릭 가능). 코드 기본값이 없다 — 데이터가 적는다. */
        PROPERTY( Required, Min = 0.0, Tooltip = "Seconds a stolen audible voice fades out before its sound stops (0 cuts it at once)", Units = s )
        Duration _voiceStealFadeSeconds{};
        /** @brief 뺏겨 줄어드는 보이스가 쓰는 여분 슬롯 수입니다. 한 페이드 동안 이만큼 더 뺏으면 그다음은 바로 끊긴다. 코드 기본값이 없다. */
        PROPERTY( Required, Tooltip = "Extra slots stolen voices fade out in; steals beyond this within one fade cut at once" )
        uint32 _maxStealFadeVoiceCount{ 0 };

        /** @brief 이름, 루트, 부모, 센드, 고리를 검사합니다. 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;

        /** @brief 버스 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findBusIndex( const hashed_string& name ) const;
        /** @brief 스냅샷입니다. 없으면 nullptr 입니다. */
        const AudioSnapshotDef* findSnapshot( const hashed_string& name ) const;
        /** @brief 버스의 이펙트 서술입니다. 없으면 nullptr 입니다. */
        const AudioEffectDef* findEffect( uint32 busIndex, const hashed_string& effectName ) const;
        /** @brief 감쇠 프리셋입니다. 없으면 nullptr 입니다. */
        const AudioAttenuationDef* findAttenuation( const hashed_string& name ) const;
        /**
         * @brief 처리 순서(보내는 버스가 받는 버스보다 앞)를 만듭니다. 부모와 센드를 간선으로 본 위상 정렬입니다.
         * @return 고리가 있으면 false 를 반환합니다.
         */
        [[nodiscard]] bool makeProcessingOrder( vector<uint32>& outListBusIndex ) const;

        /** @brief 감쇠 프리셋 목록을 검사합니다(이름, 거리, 곡선 점 순서). 이벤트 라이브러리도 같은 검사를 씁니다. */
        static void validateAttenuations( const vector<AudioAttenuationDef>& listAttenuation, ValidationContext& context );
        /** @brief 스냅샷이 가리키는 버스, 센드, 이펙트, 파라미터가 그래프에 있는지 검사합니다. */
        void validateSnapshots( ValidationContext& context ) const;
        /** @brief 곡선 점이 입력 오름차순인지입니다. */
        static bool isCurveSorted( const vector<AudioCurvePoint>& listPoint );

        /** @brief 파일 없이 쓰는 기본 그래프입니다. master 아래에 music, sfx, voice, ambient, ui 버스가 있고 센드는 없습니다. */
        static AudioMixerDef makeDefault();
    };
} // namespace sw
