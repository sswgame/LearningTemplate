/**
 * @file VisemeTrack.h
 * @brief 립싱크입니다. 음성 클립을 진폭과 주파수 대역 에너지로 나눠 비즘(viseme) 가중치 트랙으로 분석합니다(오프라인 임포트). 트랙이 없으면 진폭만 사용합니다(런타임).
 * @details 언리얼 립싱크 플러그인(OVR LipSync, 진폭 기반)에 해당한다. 단어 단위 음소 인식(음향 모델)은 하지 않는다. 대역 에너지 형태를 데이터의 비즘 대역 테이블과
 *          비교하고, 유성 프레임은 선형 예측으로 측정한 두 포먼트를 모음 비즘의 포먼트(`LipSyncViseme::_formantHz`)와 비교해 모음을 가른다.
 *          비즘에서 모프 타깃으로 가는 연결은 얼굴 리그(`FacialRig`)가 데이터로 정한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

} // namespace sw

namespace sw
{
    /** @brief 비즘이 받는 자음 단서입니다. 모음 비즘과 단서 없는 비즘은 `None` 입니다. */
    ENUM()
    enum class LipSyncConsonant : uint8
    {
        None = 0,  ///< 대역 형태(모음이면 포먼트까지)만 본다.
        Plosive,   ///< 파열음 — 무음 프레임 뒤 10 ms 창 에너지가 `_plosiveOnsetRatio` 배 넘게 오르고 그 창이 잡음(영교차 `_fricativeZeroCrossingHz` 이상)인 터짐(입술을 닫는 PP).
        Fricative, ///< 마찰음 — 영교차가 `_fricativeZeroCrossingHz` 이상인 잡음(SS · FF).
    };
} // namespace sw

namespace sw
{
    /**
     * @struct LipSyncViseme
     * @brief 분석이 고르는 비즘 하나와 그 대역 형태(저, 중, 고 에너지 비율)입니다.
     */
    REFLECT()
    struct SW_API LipSyncViseme
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Viseme name - the facial rig maps it to morph targets" )
        hashed_string _name;
        PROPERTY( Tooltip = "Energy ratio of the low, mid and high band (x, y, z) this viseme looks like" )
        float3 _bandShape{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Units = Hz, Tooltip = "First and second formant of a vowel viseme (0,0: not a vowel - the band shape alone decides)" )
        float2 _formantHz{ 0.0f, 0.0f };
        PROPERTY( Tooltip = "Consonant cue that adds _consonantWeight to this viseme's score (None for vowels and silence)" )
        LipSyncConsonant _consonant{ LipSyncConsonant::None };

        bool isVowel() const { return _formantHz._x > 0.0f && _formantHz._y > 0.0f; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct LipSyncSettings
     * @brief 분석 표(데이터, `engine/animation/lip_sync.xml`)입니다. 첫 비즘은 무음(sil)으로 씁니다.
     * @details 파일은 리플렉션 구조체로 읽는다(`ConfigSubsystem::readConfigXMLDocument` — 모르는 속성 · 자식 · 읽지 못한 값 · 범위 밖 숫자는 오류). 칸 표는 PROPERTY 가 기준이다.
     *          대역은 (낮은 Hz, 높은 Hz) 쌍이고, 비즘은 둘 이상이며 `_fallbackViseme` 은 그 가운데 하나여야 한다(`validate`).
     */
    REFLECT()
    struct SW_API LipSyncSettings
    {
        REFLECT_BODY();
        friend struct AssetTypeLoader;

        /** @brief 이 데이터 종류입니다(등록은 `VisemeTrack.cpp` 의 공유 캐시 줄이 로더를 더한다). 공유 캐시의 종류 이름이 이 정의의 이름이다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( "lipsync", AssetPathRule{ {}, {}, "/animation/lip_sync.xml" }, {} );

        PROPERTY( Tooltip = "Visemes the analysis picks from (at least two; the first one is silence)" )
        vector<LipSyncViseme> _listViseme;
        PROPERTY( Units = Hz, Tooltip = "Low band pass range (low, high)" )
        float2 _lowBandHz{ 150.0f, 600.0f };
        PROPERTY( Units = Hz, Tooltip = "Mid band pass range (low, high)" )
        float2 _midBandHz{ 600.0f, 1600.0f };
        PROPERTY( Units = Hz, Tooltip = "High band pass range (low, high)" )
        float2 _highBandHz{ 1600.0f, 7000.0f };
        PROPERTY( Min = 0.0, Units = fps, Tooltip = "Viseme track frames per second (greater than 0)" )
        float32 _frameRate{ 30.0f };
        PROPERTY( Min = 0.0, Tooltip = "RMS below this is silence" )
        float32 _silenceRms{ 0.02f };
        PROPERTY( Min = 0.0, Tooltip = "RMS at which the mouth is fully open (above the silence RMS)" )
        float32 _fullRms{ 0.25f };
        PROPERTY( Min = 0.0, Tooltip = "Sharpness of the band shape comparison (inverse softmax temperature)" )
        float32 _sharpness{ 8.0f };
        PROPERTY( Min = 0.0, Tooltip = "Score a vowel viseme gains when the frame's measured formants match its _formantHz (voiced frames only)" )
        float32 _formantWeight{ 6.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "High band energy ratio above which a frame is unvoiced (hiss) and formants are not compared" )
        float32 _unvoicedHighBandRatio{ 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Score a consonant viseme gains when its cue (plosive burst or fricative noise) is found in the frame" )
        float32 _consonantWeight{ 6.0f };
        PROPERTY( Min = 1.0, Tooltip = "Energy rise between consecutive 10 ms windows after a silent frame that marks a plosive burst when that window is noise (greater than 1)" )
        float32 _plosiveOnsetRatio{ 4.0f };
        PROPERTY( Min = 0.0, Units = Hz, Tooltip = "Zero crossings per second at or above which a frame is fricative noise (voiced speech stays below)" )
        float32 _fricativeZeroCrossingHz{ 3000.0f };
        PROPERTY( Tooltip = "Viseme the amplitude drives when there is no track" )
        hashed_string _fallbackViseme;

        /** @brief XML 을 읽고 검사합니다. 틀리면 오류를 남기고 false 이며, 내용은 부르기 전 그대로입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xml, string_view sourceLabel );
        /** @brief 프레임 속도 · RMS 순서 · 대역 순서 · 비즘 수 · 대체 비즘을 봅니다. 어긋나면 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 비즘 번호입니다. 없으면 없음입니다. */
        optional<uint32> findVisemeIndex( const hashed_string& name ) const;

    private:
        /** @brief 에셋 경로의 표를 읽습니다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<LipSyncSettings>::acquire` 로 한 벌을 쥔다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
    };

    /**
     * @brief 립싱크 분석 표를 경로마다 한 벌 나눠 줍니다("lipsync", 인스턴스화는 `VisemeTrack.cpp`). 다시 읽으면 새 판을 넣습니다(멤버로 쥐는 쪽은 `SharedAssetRef` 로 새 판을 본다).
     * @details 얼굴 컴포넌트마다 엔진 기본 표를 다시 읽지 않는다(첫 말하기에서 받는다). 오프라인 임포트(`LipSyncImporter`)도 같은 한 벌을 읽는다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, LipSyncSettings );
} // namespace sw

namespace sw
{
    /** @brief 비즘 트랙 파일 루트의 모양입니다. 목록은 자식 원소라 `VisemeTrack::loadFromRoot` 가 푼다(프레임 줄은 가중치 목록 글이다). */
    REFLECT()
    struct SW_API VisemeTrackFileShape
    {
        REFLECT_BODY();

        PROPERTY( Required, ExternalKey = "_frameRate" )
        float32 _frameRate{ 0.0f };
        PROPERTY( HandRead, ExternalKey = "_listViseme" )
        vector<hashed_string> _listViseme{};
        PROPERTY( HandRead, ExternalKey = "_listFrame" )
        vector<string> _listFrame{};
    };

    /** @brief `<_listFrame>` 안에 되풀이하는 줄 원소의 이름입니다. */
    REFLECT()
    struct SW_API VisemeTrackFrameListShape
    {
        REFLECT_BODY();

        PROPERTY( HandRead, Name = "Frame" )
        vector<string> _listFrame{};
    };

    /**
     * @struct VisemeTrack
     * @brief 비즘 가중치 트랙(곡선 묶음)입니다. 프레임 × 비즘 가중치이며, 음성 곁 `<…>/voice/<음성>.visemes.xml` 로 저장합니다(`App --import-models` 의 립싱크 임포트, `LipSyncImporter`).
     * @details 형식은 `<VisemeTrack _frameRate="30"><_listViseme><item>이름</item>…</_listViseme><_listFrame><Frame>가중치,가중치,…</Frame>…</_listFrame></VisemeTrack>` 이다.
     */
    struct SW_API VisemeTrack
    {
        /** @brief 트랙 파일 확장자입니다(음성 파일의 확장자를 이것으로 바꾼다). */
        static constexpr string_view kExtension = ".visemes.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `VisemeTrack.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDef kAssetType{ "VisemeTrack", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        vector<hashed_string> _listViseme;
        vector<float32>       _listWeight; ///< 프레임 우선(`[frame * visemeCount + viseme]`)
        float32               _frameRate{ 30.0f };

        uint32   getVisemeCount() const { return static_cast<uint32>( _listViseme.size() ); }
        uint32   getFrameCount() const { return _listViseme.empty() ? 0u : static_cast<uint32>( _listWeight.size() / _listViseme.size() ); }
        Duration getDuration() const { return _frameRate > 0.0f ? Duration::fromSeconds( static_cast<float32>( getFrameCount() ) / _frameRate ) : Duration::zero(); }
        /** @brief 시각 @p time(초)의 비즘 가중치들입니다(두 프레임 사이 선형). @p outListWeight 는 비즘 수입니다. 끝을 지나면 모두 0 입니다. */
        void sample( float32 time, vector<float32>& outListWeight ) const;

        [[nodiscard]] bool loadFromDetachedText( string_view xml, string_view sourceLabel );
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        string             toXML() const;
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 음성을 두는 폴더 이름입니다. 이 폴더의 소리가 립싱크 임포트의 원본이다(정체성 규칙 `AssetIdentity.json` 의 원본 폴더). */
        static constexpr string_view kVoiceFolder = "voice";
        /**
         * @brief 음성 경로의 트랙 경로입니다(`a/voice/b/line.wav` → `a/voice/b/line.visemes.xml`). 음성 폴더 안의 소리가 아니면 빈 글입니다.
         * @details 곁 파일 규칙(`SW_ASSET_COMPANION( VoiceVisemeTrack, … )`)이기도 하다. 팩은 리치로 고르므로 담긴 음성에서 트랙으로 가는 고리가 이 규칙이다.
         *          트랙은 음성 곁 같은 이름이고, 규칙 표 `makeOutputID` 와 같은 함수(`AssetImportedFolder::makePackedOutputID`)로 짓는다. 런타임이라 개발 정책 파일은 읽지 않는다.
         */
        static string makePathForAudio( string_view audioPath );

    private:
        /** @brief 찾은 루트를 읽습니다. 글 입구(`loadFromDetachedText`)와 에셋 입구(`loadFromAsset`)가 `XMLReadUtil` 의 문서 읽기로 함께 쓴다. */
        [[nodiscard]] bool loadFromRoot( const XMLNode& root, ValidationContext& context );

    public:
        // 음성 분석입니다. 프레임마다 RMS 와 세 대역(바이쿼드 대역 통과) 에너지를 재고, 대역 형태를 비즘 테이블과 비교해 가중치를 냅니다.
        // 입력은 모노 float 샘플이다. 소리 파일을 디코드하는 일(`AudioClipData::copyMonoSamples`)은 Audio 쪽, 일괄 임포트(`LipSyncImporter`)는 에디터에 있다.
        /** @brief 모노 표본을 트랙으로 분석합니다. */
        static void analyze( const vector<float32>& listSample, uint32 sampleRate, const LipSyncSettings& settings, VisemeTrack& outTrack );
        /** @brief 시각 @p time 근처(한 프레임 창)의 RMS 를 반환합니다. 트랙이 없을 때 런타임 진폭 립싱크가 씁니다. */
        static float32 computeRms( const vector<float32>& listSample, uint32 sampleRate, float32 time, Duration windowSeconds );
        /** @brief RMS 를 입 벌림 [0, 1] 로 바꿉니다(무음 아래 0, full 위 1). */
        static float32 computeOpenness( float32 rms, const LipSyncSettings& settings );
        /**
         * @brief 표본 한 창의 첫째 · 둘째 포먼트(Hz)를 측정합니다 — 선형 예측(LPC) 포락선의 처음 두 봉우리입니다. 봉우리가 둘 없으면 false 입니다.
         * @details 높은 표본율은 약 16 kHz 로 평균 솎아 내고(포먼트는 4 kHz 아래다), 프리엠퍼시스 · 해밍 창 · 자기상관 · Levinson-Durbin 을 거친다(Praat 의 Burg 대신 자기상관법).
         */
        [[nodiscard]] static bool tryComputeFormants( const float32* pSample, size_t sampleCount, uint32 sampleRate, float2& outFormantHz );
    };
} // namespace sw
