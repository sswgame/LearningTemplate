/**
 * @file RhythmChart.h
 * @brief 건반 리듬 게임의 채보를 담습니다. 노트(레인, 박, 롱노트 끝 박), BPM 변화, 정지, 변박, 박과 초의 변환, 화면 스크롤 위치를 다룹니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLCatalogRoot;
    class XMLNode;

    /** @brief 노트가 판정선으로 내려오는 빠르기를 정하는 방식입니다. */
    ENUM()
    enum class RhythmScrollMode : uint8
    {
        ConstantSpeed = 0, ///< 시간 기반이다. BPM 이 바뀌어도 내려오는 빠르기가 같고, 정지에서도 계속 내려온다
        FollowBpm          ///< 박 기반이다. 빠른 구간은 빨리, 정지에서는 멈춘다(비트매니아 기본)
    };

    /** @brief 노트 하나입니다. 시각은 채보를 읽을 때 박에서 계산해 둡니다(채보 오프셋을 포함한 음악 시각입니다). */
    struct RhythmNote
    {
        float32 _beat{ 0.0f };
        float32 _endBeat{ 0.0f }; ///< 롱노트의 끝 박이다(보통 노트는 `_beat` 와 같다)
        float32 _time{ 0.0f };    ///< 단위는 초이다
        float32 _endTime{ 0.0f };
        int32   _lane{ 0 };
        uint8   _bLong{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief `<Chart>` 루트 속성의 스키마입니다. `bpm` 은 `<Bpm>` 원소가 하나도 없을 때의 한 박자 빠르기입니다. */
    REFLECT()
    struct RhythmChartRootDef
    {
        REFLECT_BODY();

        PROPERTY()
        string _title{};
        PROPERTY()
        string _artist{};
        PROPERTY( Min = 1.0 )
        float32 _bpm{ 120.0f };
        PROPERTY()
        float32 _offset{ 0.0f }; ///< 첫 박의 시각(초)
        PROPERTY( Min = 0 )
        int32 _level{ 0 };
        PROPERTY( Name = "lanes", Min = 1, Max = 16 )
        int32 _laneCount{ 7 };
        PROPERTY( HandRead )
        float32 _baseBpm{ 0.0f }; ///< 적지 않으면 0 박의 BPM 이라(변속 표를 읽은 뒤에야 안다) 차트가 손으로 읽는다
    };
} // namespace sw

namespace sw
{
    /** @brief `<Note lane="0" beat="4" endBeat="6"/>` — 노트 하나입니다. `endBeat` 를 적으면 롱노트이고 `beat` 보다 앞일 수 없습니다. */
    REFLECT()
    struct RhythmNoteDef
    {
        REFLECT_BODY();

        PROPERTY( Required, HandRead )
        int32 _lane{ 0 }; ///< 상한이 차트의 레인 수라 차트가 손으로 읽는다
        PROPERTY( Required, Min = 0.0 )
        float32 _beat{ 0.0f };
        PROPERTY()
        optional<float32> _endBeat{}; ///< 적으면 롱노트의 끝 박이다
    };
} // namespace sw

namespace sw
{
    /** @brief BPM 변화입니다. */
    REFLECT()
    struct RhythmBpmChange
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0 )
        float32 _beat{ 0.0f };
        PROPERTY( Required, Min = 1.0 )
        float32 _bpm{ 120.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 정지입니다. 이 박에서 음악은 흐르지만 박은 `_seconds` 동안 멈춥니다. */
    REFLECT()
    struct RhythmStop
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0 )
        float32 _beat{ 0.0f };
        PROPERTY( Required, Min = 0.001 )
        float32 _seconds{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 변박입니다. 이 박에서 새 마디가 시작되고 마디 길이가 `_beatsPerMeasure` 박이 됩니다. */
    REFLECT()
    struct RhythmMeasureChange
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0 )
        float32 _beat{ 0.0f };
        PROPERTY( Min = 0.001 )
        float32 _beatsPerMeasure{ 4.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 박과 초를 변환하는 테이블의 한 점입니다. 이 박부터 다음 점까지 박마다 `_secondsPerBeat` 초이고, 이 박에서 먼저 `_stop` 만큼 멈춥니다.
     * @details 이 박 위에 놓인 노트는 정지가 시작될 때(`_time`) 친다(스텝매니아와 BMS 도 같다).
     */
    struct RhythmTimingPoint
    {
        float32  _beat{ 0.0f };
        float32  _time{ 0.0f };
        float32  _secondsPerBeat{ 0.5f };
        Duration _stop{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class RhythmChart
     * @brief `<Chart title=".." artist=".." level="12" lanes="7" offset="0.05"><Bpm beat="0" bpm="140"/><Stop beat="16" seconds="0.5"/>
     *        <Measure beat="32" beatsPerMeasure="3"/><Note lane="0" beat="1.5"/><Note lane="3" beat="4" endBeat="6"/></Chart>` 를 읽습니다.
     * @details `offset` 은 박 0 이 오는 음악 시각(초)이다. BPM 변화와 정지는 읽을 때 박 순으로 적분해 테이블(`RhythmTimingPoint`)로 두고,
     *          박에서 초로, 초에서 박으로의 변환은 그 테이블을 이분 탐색한다. 노트는 시각, 레인 순으로 정렬한다. 같은 레인에서 앞 롱노트가 끝나기 전에 시작하는 노트는
     *          경고하고 버린다. 엔진 없이 쓸 수 있는 보통 클래스이다.
     */
    class SW_KIT_API RhythmChart
    {
        friend struct AssetTypeLoader;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<RhythmChart>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".chart.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `RhythmChart.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "RhythmChart", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        RhythmChart();

        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} );

        /** @brief 박의 음악 시각(초)을 반환합니다. 박 0 보다 앞은 첫 BPM 으로 늘려서 계산합니다. */
        float32 convertBeatToSeconds( float32 beat ) const;
        /** @brief 음악 시각(초)에 해당하는 박을 반환합니다. 정지 동안은 정지한 박 그대로입니다. */
        float32 convertSecondsToBeat( float32 seconds ) const;
        /** @brief 그 박의 BPM 을 반환합니다. */
        float32 findBpmAt( float32 beat ) const;

        /**
         * @brief 노트가 판정선 위로 얼마나 떨어져 있는지 반환합니다(판정선이 0 이고 위가 +). @p hiSpeed 는 "기준 BPM 에서 1초 뒤 노트의 거리" 입니다.
         * @details `ConstantSpeed` 는 (노트 시각 - 지금) x hiSpeed 이고, `FollowBpm` 은 (노트 박 - 지금 박) x 기준 BPM 의 박 길이 x hiSpeed 이다.
         *          기준 BPM(`baseBpm`, 없으면 첫 BPM)의 구간에서는 두 방식이 같은 위치를 낸다.
         */
        float32 computeNoteY( float32 noteBeat, float32 currentTime, float32 hiSpeed, RhythmScrollMode mode = RhythmScrollMode::ConstantSpeed ) const;

        /** @brief 박 0 부터 @p endBeat 까지 마디선의 박을 채웁니다(변박을 반영하며 기본은 4박입니다). */
        void fillMeasureLineBeats( float32 endBeat, vector<float32>& outListBeat ) const;

        const vector<RhythmNote>&          getNotes() const { return _listNote; }
        const vector<RhythmTimingPoint>&   getTimingPoints() const { return _listTimingPoint; }
        const vector<RhythmMeasureChange>& getMeasureChanges() const { return _listMeasureChange; }
        const string&                      getTitle() const { return _title; }
        const string&                      getArtist() const { return _artist; }
        float32                            getOffset() const { return _offset; }
        float32                            getBaseBpm() const { return _baseBpm; }
        int32                              getLevel() const { return _level; }
        int32                              getLaneCount() const { return _laneCount; }
        /** @brief 판정 수를 반환합니다. 노트마다 하나이고, 롱노트는 머리와 끝으로 둘입니다. */
        int32 getJudgmentCount() const { return _judgmentCount; }
        /** @brief 마지막 노트(롱노트는 끝)의 시각을 반환합니다. */
        float32 getEndTime() const { return _endTime; }

    private:
        /** @brief 에셋 경로의 악보를 읽습니다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<RhythmChart>::acquire` 로 한 벌을 쥔다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        void               makeTimingPoints( const vector<RhythmBpmChange>& listBpmChange, const vector<RhythmStop>& listStop );

    private:
        vector<RhythmNote>          _listNote;
        vector<RhythmTimingPoint>   _listTimingPoint; ///< 박 순서이며 곧 시각 순서이다
        vector<RhythmMeasureChange> _listMeasureChange;
        string                      _title;
        string                      _artist;
        float32                     _offset;
        float32                     _baseBpm;
        float32                     _endTime;
        int32                       _level;
        int32                       _laneCount;
        int32                       _judgmentCount;
    };

    /**
     * @brief 악보를 경로마다 한 벌 나눠 줍니다("RhythmChart", 인스턴스화는 `RhythmChart.cpp`). 제자리에서 다시 읽습니다.
     * @details 연주 세션(`RhythmPlaySession`)은 악보를 빌려 읽고 실행 상태(판정 · 콤보)는 자기가 든다 — 같은 곡을 여러 자리가 연주해도 악보는 한 벌이다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, RhythmChart );
} // namespace sw
