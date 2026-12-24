/**
 * @file AudioEventLibrary.h
 * @brief 사운드 이벤트 데이터입니다(`*.audioevents.xml`). 컨테이너(랜덤, 순서, 레이어)의 클립, 볼륨과 피치 범위, 쿨다운, 동시 재생 상한과 뺏기 규칙,
 *        우선순위, 들리지 않을 때의 가상화, 파라미터(RTPC)에서 볼륨, 피치, 로우패스로 가는 곡선을 담습니다.
 * @details Wwise 의 Event, Random/Sequence/Blend Container, Playback Limit, RTPC 와 FMOD 의 Event, Multi Instrument, Parameter,
 *          언리얼의 Sound Cue(Random, Concatenator 노드), Sound Concurrency 에 해당한다. 게임 코드는 이벤트 이름만 안다
 *          (`AudioEngine::postEvent( "Footstep", emitter )`). 어떤 클립을 어떻게 낼지는 이 데이터가 정한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/AudioSpatializer.h"
#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 이벤트가 클립을 고르는 방식입니다. */
    ENUM()
    enum class AudioContainerKind : uint8
    {
        Random = 0, ///< 가중치로 하나를 고른다(바로 앞에 낸 것은 피한다. `_bAvoidRepeat`).
        Sequence,   ///< 적은 순서대로 하나씩 낸다. 끝나면 처음으로 돌아가며 이벤트마다 커서를 둔다.
        Layer,      ///< 전부 함께 낸다(Wwise Blend, FMOD 멀티 레이어).
    };

    /** @brief 동시 재생 상한에 닿았을 때 새 재생을 어떻게 할지입니다. */
    ENUM()
    enum class AudioStealPolicy : uint8
    {
        Reject = 0, ///< 새 재생을 버린다
        Oldest,     ///< 가장 먼저 시작한 것을 멈추고 새것을 낸다
        Quietest,   ///< 가장 작게 들리는 것을 멈춘다
        Farthest,   ///< 리스너에서 가장 먼 것을 멈춘다
    };

    /** @brief 들리지 않거나 실제 보이스 상한 밖일 때 보이스를 어떻게 할지입니다. */
    ENUM()
    enum class AudioVirtualMode : uint8
    {
        Virtualize = 0, ///< 섞지 않고 시간만 흐르게 둔다. 다시 들리면 그 위치에서 이어진다.
        Stop,           ///< 멈춘다(짧은 원샷).
        KeepReal,       ///< 항상 섞는다(음악, 중요한 대사).
    };

    /** @brief 파라미터가 바꾸는 것입니다. 곡선의 y 단위가 정해집니다. */
    ENUM()
    enum class AudioParameterTarget : uint8
    {
        Volume = 0, ///< dB
        Pitch,      ///< 반음 단위다.
        LowPass,    ///< Hz
    };
} // namespace sw

namespace sw
{
    /** @brief 컨테이너의 클립 하나입니다. */
    REFLECT()
    struct SW_API AudioClipEntry
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "The clip (wav, ogg) or the sound graph (.audiograph.xml)" )
        AssetRef<AudioPlayableAsset> _path;
        PROPERTY( Meta = "Localizable", Tooltip = "Subtitle text key (Namespace.Key in a string table) shown when this clip starts; empty shows none" )
        hashed_string _subtitleKey{};
        PROPERTY( Min = 0.0, Tooltip = "Random container weight" )
        float32 _weight{ 1.0f };
        PROPERTY( Tooltip = "Per-clip volume trim", Meta = "Units=dB" )
        float32 _volumeDb{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 게임 파라미터 하나입니다(Wwise RTPC, FMOD parameter). 게임이 `setParameter` 로 값을 넣고, 엔진이 `_seekSpeed` 로 따라갑니다.
     */
    REFLECT()
    struct SW_API AudioParameterDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Parameter name" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Lowest value" )
        float32 _minValue{ 0.0f };
        PROPERTY( Tooltip = "Highest value" )
        float32 _maxValue{ 1.0f };
        PROPERTY( Tooltip = "Value before the game sets one" )
        float32 _defaultValue{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Units per second the value moves toward a new target; 0 jumps" )
        float32 _seekSpeed{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 파라미터 하나를 이벤트의 볼륨, 피치, 로우패스로 바꾸는 곡선입니다. */
    REFLECT()
    struct SW_API AudioParameterMapping
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Parameter name (declared in the library)" )
        hashed_string _parameter{};
        PROPERTY( Tooltip = "Parameter value -> output; output is dB, semitones or Hz by target" )
        FloatCurve _curve{};
        PROPERTY( Tooltip = "What the curve drives" )
        AudioParameterTarget _target{ AudioParameterTarget::Volume };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 사운드 이벤트 하나입니다.
     * @code
     *     <AudioEventDef _name="Footstep" _bus="sfx" _attenuation="Small" _container="Random" _maxInstances="4" _steal="Oldest"
     *                     _priority="40" _cooldown="0.05" _volumeDbMin="-3" _pitchMin="-1" _pitchMax="1">
     *         <_listClip><AudioClipEntry _path="guid:…" /><AudioClipEntry _path="guid:…" /></_listClip>
     *     </AudioEventDef>
     *     <AudioEventDef _name="FootstepHeavy" _parentEvent="Footstep" _volumeDbMin="0" _pitchMin="-4" _pitchMax="-2" />
     * @endcode
     * @details `_parentEvent` 는 같은 라이브러리(파일 상속을 합친 결과)의 다른 이벤트를 부모로 삼아 다른 칸만 적는 프리셋이다(언리얼 MetaSound Preset 자리). 클립 목록은 적으면 통째로 바뀐다.
     *          읽기는 부모를 펼친 한 벌을 채우고 `_parentEvent` 를 그대로 둔다. 쓰기(`AudioEventLibrary::saveToString`)는 부모와 다른 칸만 다시 적는다 — 합치기와 차이는 `DataInheritance` 하나이고, 순환 · 없는 부모는 같은 오류다.
     */
    REFLECT()
    struct SW_API AudioEventDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Event name game code posts" )
        hashed_string _name{};
        PROPERTY( Tooltip = "Preset parent: another event of this library; only the fields that differ from it are saved" )
        hashed_string _parentEvent{};
        PROPERTY( NameSource = AudioBus, Tooltip = "Bus the voices go to" )
        hashed_string _bus{};
        PROPERTY( Tooltip = "Attenuation preset; empty plays 2D (no spatialization)" )
        hashed_string _attenuation{};
        PROPERTY( Meta = "Localizable", Tooltip = "Speaker name key (Namespace.Key) of the clip subtitles; empty hides the speaker line" )
        hashed_string _subtitleSpeakerKey{};
        PROPERTY( Tooltip = "Clips of the container" )
        vector<AudioClipEntry> _listClip{};
        PROPERTY( Tooltip = "Parameter curves (RTPC)" )
        vector<AudioParameterMapping> _listParameterMap{};
        PROPERTY( Tooltip = "Random volume range low end", Meta = "Units=dB" )
        float32 _volumeDbMin{ 0.0f };
        PROPERTY( Tooltip = "Random volume range high end", Meta = "Units=dB" )
        float32 _volumeDbMax{ 0.0f };
        PROPERTY( Tooltip = "Random pitch range low end", Meta = "Units=semitones" )
        float32 _pitchMin{ 0.0f };
        PROPERTY( Tooltip = "Random pitch range high end", Meta = "Units=semitones" )
        float32 _pitchMax{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Posts closer together than this are dropped", Units = s )
        Duration _cooldown{};
        PROPERTY( Min = 0.0, Tooltip = "Fade in on start", Units = s )
        Duration _fadeIn{};
        PROPERTY( Min = 0.0, Tooltip = "Fade out on stop and steal", Units = s )
        Duration _fadeOut{ Duration::fromMilliseconds( 50 ) };
        PROPERTY( Tooltip = "Most instances alive at once; 0 is unlimited" )
        uint32 _maxInstances{ 0 };
        PROPERTY( Min = 0, Max = 100, Tooltip = "Higher keeps a real voice when voices run out" )
        int32 _priority{ 50 };
        PROPERTY( Tooltip = "Clip choice" )
        AudioContainerKind _container{ AudioContainerKind::Random };
        PROPERTY( Tooltip = "What to do when the instance limit is reached" )
        AudioStealPolicy _steal{ AudioStealPolicy::Oldest };
        PROPERTY( Tooltip = "What to do when inaudible or out of real voices" )
        AudioVirtualMode _virtual{ AudioVirtualMode::Virtualize };
        PROPERTY( Tooltip = "At the end: stop (Once) or repeat from the start until stopped (Loop); PingPong is rejected" )
        LoopMode _loopMode{ LoopMode::Once };
        PROPERTY( Tooltip = "Random container avoids repeating the previous clip" )
        bool _bAvoidRepeat{ true };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 이벤트 라이브러리 파일 하나입니다. 파라미터, 감쇠 프리셋, 이벤트를 담으며, 게임마다 하나 이상 둡니다(`game/audio/<게임>/<이름>.audioevents.xml`).
     * @details 이름이 비었거나 겹치거나, 이벤트가 모르는 파라미터를 쓰거나, 클립이 없거나, 범위가 거꾸로면 읽기 오류다.
     *          화자 키(`_subtitleSpeakerKey`)가 있는데 자막 키(`AudioClipEntry::_subtitleKey`)를 가진 클립이 없어도 오류다(화자만 있는 자막은 없다).
     *          버스와 감쇠 이름은 로드하는 엔진의 그래프와 대조한다(`AudioEngine::loadEventLibrary`).
     *          루트의 `_base="<부모 라이브러리>"` 는 파일 전체를 물려받고 이름으로 합친다(`docs/agents/DataInheritance.md`). 게임 라이브러리가 공통 라이브러리의 이벤트만 고칠 때 쓴다.
     */
    REFLECT()
    struct SW_API AudioEventLibrary
    {
        REFLECT_BODY();
        /** @brief 이벤트 라이브러리 파일의 접미사입니다. 에디터 종류 등록(`Editor/AssetTypeActions`)이 이 값을 씁니다. */
        static constexpr string_view kExtension = ".audioevents.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AudioEventLibrary.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDef kAssetType{ "AudioEventLibrary", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        PROPERTY( Tooltip = "Game parameters (RTPC)" )
        vector<AudioParameterDef> _listParameter{};
        PROPERTY( Tooltip = "Attenuation presets local to this library" )
        vector<AudioAttenuationDef> _listAttenuation{};
        PROPERTY( HideInInspector, Tooltip = "Events" ) // 이벤트 창의 목록이 고친다
        vector<AudioEventDef> _listEvent{};

        /** @brief 에셋 경로의 XML 을 읽고 검사합니다. 실패하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 문자열을 펼쳐(파일 `_base`, 이벤트 `_parentEvent`) 읽고 검사합니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = "<text>" );

        /** @brief 파일 안에서만 정해지는 규칙(이름, 클립, 범위, 파라미터 이름, 곡선 순서)을 검사합니다. */
        void validate( ValidationContext& context ) const;
        /**
         * @brief 라이브러리를 읽기와 같은 XML 형식으로 씁니다(`loadFromDetachedText` 가 다시 읽는다). `_parentEvent` 를 가진 이벤트는 그 부모와 다른 칸만 씁니다.
         * @return 프리셋 부모가 없거나 도는 라이브러리(`validate` 가 거르는 꼴)는 오류를 남기고 빈 글입니다.
         */
        string saveToString() const;
        /**
         * @brief 검사(`validate`)를 통과한 라이브러리를 에셋 경로의 파일에 씁니다. 에디터의 오디오 이벤트 창이 고친 데이터를 저장하는 길입니다.
         * @details 검사를 통과하지 못하면 쓰지 않는다 — 읽을 수 없는 파일을 남기지 않는다. 저장한 파일은 에셋 핫 리로드가 엔진에 다시 올린다.
         *          지금 파일이 `_base` 를 적었으면 부모와 다른 칸만 쓴다 — 변형을 모든 칸을 적은 파일로 끊지 않는다. 부모를 읽지 못하면 쓰지 않는다.
         *          이벤트 프리셋(`_parentEvent`)도 부모 이벤트와의 차이로 쓴다(`saveToString`).
         * @return 검사 실패나 쓰기 실패면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool saveToAsset( const AbsolutePath& absPath ) const;

        /** @brief 이벤트입니다. 없으면 nullptr 입니다. */
        const AudioEventDef* findEvent( const hashed_string& name ) const;
        /** @brief 고칠 이벤트입니다(에디터가 사본 라이브러리를 고칠 때). 없으면 nullptr 입니다. */
        AudioEventDef* findEvent( const hashed_string& name );
        /** @brief 파라미터입니다. 없으면 nullptr 입니다. */
        const AudioParameterDef* findParameter( const hashed_string& name ) const;
        /** @brief 이 라이브러리가 선언한 감쇠입니다. 없으면 nullptr 입니다(믹서의 감쇠는 `AudioMixerDef::findAttenuation`). */
        const AudioAttenuationDef* findAttenuation( const hashed_string& name ) const;
    };
} // namespace sw
