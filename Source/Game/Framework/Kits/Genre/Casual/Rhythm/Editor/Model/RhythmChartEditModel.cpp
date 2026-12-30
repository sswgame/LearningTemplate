#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Editor/Model/RhythmChartEditModel.h"

#include "Core/Base/Constants.h"
#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct RhythmChartEditModelInternal
        {
            // 원소 이름은 런타임 로더(`RhythmChart::loadRoot`)가 읽는 철자다.
            static constexpr const utf8* kNoteElement = "Note";

            /** @brief 두 박을 같은 자리로 보는 차이입니다 — 셋잇단(1/3 박)처럼 float 로 딱 떨어지지 않는 맞춤 걸음의 오차보다 크고 가장 잔 걸음(1/8 박)보다 훨씬 작다. */
            static constexpr float32 kBeatTolerance = MathUtil::kCoarseEpsilon;

            /**
             * @brief 빠르기 표지 종류 하나의 반사 정의와 새 표지에 적을 값입니다. 행은 이 표의 차례(종류 순)로 선다.
             * @details 런타임 채보는 변속 · 정지를 박 → 초 표(`RhythmTimingPoint`)로 적분해 두고 정의 값을 들지 않는다. 세 정의의 칸은 모두 수라
             *          적지 않은 칸이 읽는 값은 정의의 기본 인스턴스와 같다 — 반사 칸 줄은 그것을 읽는다.
             */
            struct TimingTypeRow
            {
                using TypeFunction     = const TypeInfo* ( * )();
                using DefaultsFunction = const void* ( * )();
                using ValueFunction    = float32 ( * )( const RhythmChart& chart, float32 beat );
                using NameFunction     = string ( * )();

                RhythmTimingType _type;
                TypeFunction     _pFindType;
                DefaultsFunction _pFindDefaults;
                NameFunction     _pFindBeatAttribute;  ///< 그 종류 정의의 `_beat` 속성 이름
                NameFunction     _pFindValueAttribute; ///< 새 표지에 함께 적는 칸(필수 칸). 없으면 nullptr
                ValueFunction    _pComputeValue;       ///< 그 칸의 값 — 놓는 것만으로 곡이 바뀌지 않는 값
            };

            template <typename TDef>
            static const void* findDefaults()
            {
                static const TDef s_defaults{};
                return &s_defaults;
            }

            /** @brief 박 @p beat 의 지금 빠르기입니다 — 새 변속 표지가 적어도 곡이 그대로다. */
            static float32 computeBpm( const RhythmChart& chart, float32 beat ) { return chart.findBpmAt( beat ); }
            /** @brief 박 @p beat 의 한 박 길이(초)입니다 — 새 정지 표지의 처음 길이. */
            static float32 computeNewStopValue( const RhythmChart& chart, float32 beat ) { return static_cast<float32>( constant::time::kSecondsPerMinute ) / chart.findBpmAt( beat ); }

            static span<const TimingTypeRow> getTimingTypeRows()
            {
                static constexpr TimingTypeRow kArrTimingType[] = {
                    {    RhythmTimingType::Bpm,     &RhythmBpmChange::StaticType,     &findDefaults<RhythmBpmChange>,&XMLFields::getMemberAttributeName<&RhythmBpmChange::_beat>,
                     &XMLFields::getMemberAttributeName<&RhythmBpmChange::_bpm>,          &computeBpm                        },
                    {   RhythmTimingType::Stop,          &RhythmStop::StaticType,          &findDefaults<RhythmStop>,      &XMLFields::getMemberAttributeName<&RhythmStop::_beat>,
                     &XMLFields::getMemberAttributeName<&RhythmStop::_seconds>, &computeNewStopValue                         },
                    {RhythmTimingType::Measure, &RhythmMeasureChange::StaticType, &findDefaults<RhythmMeasureChange>,
                     &XMLFields::getMemberAttributeName<&RhythmMeasureChange::_beat>,           nullptr,              nullptr},
                };
                return span<const TimingTypeRow>( kArrTimingType );
            }

            static const TimingTypeRow* findTimingTypeRow( RhythmTimingType type )
            {
                for ( const TimingTypeRow& typeRow : getTimingTypeRows() )
                {
                    if ( typeRow._type == type )
                        return &typeRow;
                }
                return nullptr;
            }

            /** @brief 노트 @p note 가 박 @p beat 를 차지하면 true 입니다(롱노트는 끝 박까지 — 로더가 끝 박에서 시작하는 노트를 겹친다고 본다). */
            static bool isCovering( const RhythmChartEditModel::NoteRow& note, float32 beat ) { return note._beat - kBeatTolerance <= beat && beat <= note._endBeat + kBeatTolerance; }
        };
    } // namespace

    void RhythmChartViewRange::zoom( float32 factor, float32 anchor, float64 totalBeats )
    {
        const float64 ratio   = static_cast<float64>( anchor );
        const float64 span    = _end - _begin;
        const float64 pivot   = _begin + span * ratio;
        const float64 newSpan = MathUtil::clamp( span * static_cast<float64>( factor ), kMinBeats, MathUtil::max( totalBeats, kMinBeats ) );
        _begin                = pivot - newSpan * ratio;
        _end                  = _begin + newSpan;
        scroll( 0.0, totalBeats ); // 범위 안으로 되돌린다
    }

    void RhythmChartViewRange::scroll( float64 deltaBeats, float64 totalBeats )
    {
        const float64 span = _end - _begin;
        _begin             = MathUtil::clamp( _begin + deltaBeats, 0.0, MathUtil::max( totalBeats - span, 0.0 ) );
        _end               = _begin + span;
    }

    RhythmChartEditModel::RhythmChartEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<RhythmChart>{ stack, std::move( readInteraction ) }
        , _listNote{}
        , _listTiming{}
        , _bPreviewActive{ SW_FALSE }
        , _bPreviewHeard{ SW_FALSE }
    {
    }

    void RhythmChartEditModel::rebuildRows()
    {
        using Internal = RhythmChartEditModelInternal;
        _listNote.clear();
        _listTiming.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listElement;
        for ( const Internal::TimingTypeRow& typeRow : Internal::getTimingTypeRows() )
        {
            collectChildren( parsed.getRootIndex(), EnumNameCache::getEnumName( typeRow._type ), listElement );
            const string beatName = typeRow._pFindBeatAttribute();
            for ( const int32 element : listElement )
            {
                const optional<float32> beat = findNumber( parsed.getElement( element ), beatName );
                if ( beat.has_value() )
                    _listTiming.push_back( TimingRow{ *beat, element, typeRow._type } ); // 로더가 읽은 문서라 `beat` 는 있다(Required)
            }
        }
        collectChildren( parsed.getRootIndex(), Internal::kNoteElement, listElement );
        _listNote.reserve( listElement.size() );
        const string laneName    = XMLFields::getFieldAttributeName( &RhythmNoteDef::_lane );
        const string beatName    = XMLFields::getFieldAttributeName( &RhythmNoteDef::_beat );
        const string endBeatName = XMLFields::getFieldAttributeName( &RhythmNoteDef::_endBeat );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement& note = parsed.getElement( element );
            const optional<float32>  lane = findNumber( note, laneName );
            const optional<float32>  beat = findNumber( note, beatName );
            if ( lane.has_value() == false || beat.has_value() == false )
                continue; // 로더가 읽은 문서라 두 칸은 있다(둘 다 Required) — 없으면 그 원소를 행으로 보이지 않는다
            const optional<float32> endBeat = findNumber( note, endBeatName );
            NoteRow                 row;
            row._beat    = *beat;
            row._endBeat = endBeat.has_value() ? *endBeat : *beat;
            row._lane    = MathUtil::roundToInt<int32>( *lane );
            row._element = element;
            row._bLong   = row._endBeat > row._beat;
            _listNote.push_back( row );
        }
    }

    uint32 RhythmChartEditModel::getLongNoteCount() const
    {
        uint32 count = 0;
        for ( const NoteRow& note : _listNote )
        {
            if ( note._bLong )
                ++count;
        }
        return count;
    }

    float32 RhythmChartEditModel::getEndBeat() const
    {
        float32 endBeat = 0.0f;
        for ( const NoteRow& note : _listNote )
        {
            endBeat = MathUtil::max( endBeat, note._endBeat );
        }
        return endBeat;
    }

    optional<uint32> RhythmChartEditModel::findNoteAt( int32 lane, float32 beat ) const
    {
        for ( uint32 note = 0; note < static_cast<uint32>( _listNote.size() ); ++note )
        {
            if ( _listNote[note]._lane == lane && RhythmChartEditModelInternal::isCovering( _listNote[note], beat ) )
                return note;
        }
        return nullopt;
    }

    optional<uint32> RhythmChartEditModel::addNote( int32 lane, float32 beat )
    {
        using Internal      = RhythmChartEditModelInternal;
        const bool bInChart = 0 <= lane && lane < getLaneCount() && beat >= 0.0f;
        if ( bInChart == false || findNoteAt( lane, beat ).has_value() )
            return nullopt;
        if ( addElement( getDocument().getParsed().getRootIndex(), Internal::kNoteElement,
                         { makeInteger( XMLFields::getFieldAttributeName( &RhythmNoteDef::_lane ), lane ), makeNumber( XMLFields::getFieldAttributeName( &RhythmNoteDef::_beat ), beat ) } ) == false )
            return nullopt;
        // 새 노트는 문서의 마지막 `<Note>` 다
        return _listNote.empty() ? nullopt : optional<uint32>{ static_cast<uint32>( _listNote.size() ) - 1 };
    }

    bool RhythmChartEditModel::removeNote( uint32 note )
    {
        return note < _listNote.size() && removeElement( _listNote[note]._element );
    }

    bool RhythmChartEditModel::moveNoteEdge( uint32 note, EditorTimelineDragTarget target, float32 deltaBeat, float32 minLengthBeats )
    {
        if ( note >= _listNote.size() )
            return false;
        const NoteRow& row     = _listNote[note];
        float32        beat    = row._beat;
        float32        endBeat = row._endBeat;
        // 탭 노트는 통째로만 옮긴다(가장자리가 없다). 채보에는 끝이 없다
        const bool bEdge = target == EditorTimelineDragTarget::SectionBegin || target == EditorTimelineDragTarget::SectionEnd;
        if ( row._bLong || bEdge == false )
            dragSpan( beat, endBeat, target, deltaBeat, 0.0f, MathUtil::kMaxFloat, minLengthBeats );
        // 바뀐 칸만 적는다 — 탭 노트에 `endBeat` 를 굳히지 않는다. `beat` 와 같은 `endBeat` 를 적어 둔 탭 노트는 두 칸이 함께 간다(남으면 끝이 시작보다 앞이라 로더가 거절한다).
        const string                   endBeatName = XMLFields::getFieldAttributeName( &RhythmNoteDef::_endBeat );
        const bool                     bHasEndBeat = getDocument().getParsed().getElement( row._element ).findAttributeValue( endBeatName ) != nullptr;
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( beat != row._beat )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &RhythmNoteDef::_beat ), beat ) );
        if ( bHasEndBeat && endBeat != row._endBeat )
            listAttribute.push_back( makeNumber( endBeatName, endBeat ) );
        return listAttribute.empty() == false && setAttributes( row._element, listAttribute );
    }

    bool RhythmChartEditModel::setLongNote( uint32 note, bool bLong )
    {
        if ( note >= _listNote.size() || _listNote[note]._bLong == bLong )
            return false;
        const NoteRow& row         = _listNote[note];
        const string   endBeatName = XMLFields::getFieldAttributeName( &RhythmNoteDef::_endBeat );
        if ( bLong )
            return setAttributes( row._element, { makeNumber( endBeatName, row._beat + kNewLongNoteBeats ) } );
        return removeAttribute( row._element, endBeatName );
    }

    uint32 RhythmChartEditModel::getTimingTypeCount()
    {
        return static_cast<uint32>( RhythmChartEditModelInternal::getTimingTypeRows().size() );
    }

    RhythmTimingType RhythmChartEditModel::getTimingTypeAt( uint32 index )
    {
        return RhythmChartEditModelInternal::getTimingTypeRows()[index]._type;
    }

    optional<uint32> RhythmChartEditModel::addTiming( RhythmTimingType type, float32 beat )
    {
        using Internal                                = RhythmChartEditModelInternal;
        const Internal::TimingTypeRow* const pTypeRow = Internal::findTimingTypeRow( type );
        const bool                           bInChart = isRuntimeLoaded() && beat >= 0.0f;
        if ( pTypeRow == nullptr || bInChart == false )
            return nullopt;
        vector<CatalogXMLNewAttribute> listAttribute;
        listAttribute.push_back( makeNumber( pTypeRow->_pFindBeatAttribute(), beat ) );
        if ( pTypeRow->_pFindValueAttribute != nullptr )
            listAttribute.push_back( makeNumber( pTypeRow->_pFindValueAttribute(), pTypeRow->_pComputeValue( _runtime, beat ) ) );
        if ( addElement( getDocument().getParsed().getRootIndex(), EnumNameCache::getEnumName( type ), listAttribute ) == false )
            return nullopt;
        // 행을 다시 지었다 — 새 표지는 그 종류의 마지막 원소다
        for ( uint32 timing = static_cast<uint32>( _listTiming.size() ); timing > 0; --timing )
        {
            if ( _listTiming[timing - 1]._type == type )
                return timing - 1;
        }
        return nullopt;
    }

    bool RhythmChartEditModel::removeTiming( uint32 timing )
    {
        return timing < _listTiming.size() && removeElement( _listTiming[timing]._element );
    }

    bool RhythmChartEditModel::moveTiming( uint32 timing, float32 deltaBeat )
    {
        if ( timing >= _listTiming.size() )
            return false;
        const TimingRow&                                         row      = _listTiming[timing];
        const RhythmChartEditModelInternal::TimingTypeRow* const pTypeRow = RhythmChartEditModelInternal::findTimingTypeRow( row._type );
        const float32                                            beat     = MathUtil::max( 0.0f, row._beat + deltaBeat );
        return pTypeRow != nullptr && beat != row._beat && setAttributes( row._element, { makeNumber( pTypeRow->_pFindBeatAttribute(), beat ) } );
    }

    optional<CatalogFieldSource> RhythmChartEditModel::findTimingParams( uint32 timing ) const
    {
        using Internal = RhythmChartEditModelInternal;
        if ( timing >= _listTiming.size() )
            return nullopt;
        const Internal::TimingTypeRow* const pTypeRow = Internal::findTimingTypeRow( _listTiming[timing]._type );
        if ( pTypeRow == nullptr )
            return nullopt;
        return CatalogFieldSource{ pTypeRow->_pFindType(), pTypeRow->_pFindDefaults(), _listTiming[timing]._element };
    }

    string RhythmChartEditModel::makeSiblingMusicPath( string_view chartPath )
    {
        const string_view chartSuffix = RhythmChart::kArrAssetSuffix[0]._text;
        if ( StringUtil::endsWith( chartPath, chartSuffix, TextCase::IgnoreCase ) == false )
            return {};
        string musicPath( chartPath.substr( 0, chartPath.size() - chartSuffix.size() ) );
        musicPath += AudioMusicAsset::kExtension;
        return musicPath;
    }

    bool RhythmChartEditModel::startPreview( string_view musicPath, float32 fromBeat )
    {
        AudioSubsystem* const             pAudio = editor::EditorSubsystem::findSubsystem<AudioSubsystem>();
        AudioSubsystem::MusicTrack* const pMusic = pAudio != nullptr ? pAudio->findMusic() : nullptr;
        const bool                        bReady = pMusic != nullptr && isRuntimeLoaded();
        if ( bReady == false || musicPath.empty() )
            return false;
        // 같은 곡이 나고 있어도 새 자리에서 다시 낸다(`playAdaptive` 는 나고 있는 곡의 자리를 옮기지 않는다)
        pMusic->stop();
        const float32 seconds = MathUtil::max( 0.0f, _runtime.convertBeatToSeconds( fromBeat ) );
        _bPreviewActive       = pMusic->playAdaptive( AssetID{ musicPath }, Duration::fromSeconds( seconds ) ) ? SW_TRUE : SW_FALSE;
        _bPreviewHeard        = SW_FALSE;
        return _bPreviewActive == SW_TRUE;
    }

    void RhythmChartEditModel::stopPreview()
    {
        if ( _bPreviewActive == SW_FALSE )
            return;
        _bPreviewActive                          = SW_FALSE;
        AudioSubsystem* const             pAudio = editor::EditorSubsystem::findSubsystem<AudioSubsystem>();
        AudioSubsystem::MusicTrack* const pMusic = pAudio != nullptr ? pAudio->findMusic() : nullptr;
        if ( pMusic != nullptr )
            pMusic->stop();
    }

    optional<float32> RhythmChartEditModel::updatePreview()
    {
        if ( _bPreviewActive == SW_FALSE )
            return nullopt;
        AudioSubsystem* const pAudio = editor::EditorSubsystem::findSubsystem<AudioSubsystem>();
        if ( pAudio == nullptr || pAudio->isInitialized() == false )
        {
            _bPreviewActive = SW_FALSE;
            return nullopt;
        }
        const AudioMusicStatus status   = pAudio->getEngine().getMusicStatus();
        const bool             bFlowing = status._bPlaying && status._tempo > 0.0f;
        if ( bFlowing == false )
        {
            if ( _bPreviewHeard == SW_TRUE )
                _bPreviewActive = SW_FALSE; // 흐르던 곡이 끝났다. 아직 흐른 적이 없으면 시작 명령이 오디오 스레드에 닿기 전이다
            return nullopt;
        }
        _bPreviewHeard        = SW_TRUE;
        const float64 seconds = status._beat * static_cast<float64>( constant::time::kSecondsPerMinute ) / static_cast<float64>( status._tempo );
        return _runtime.convertSecondsToBeat( static_cast<float32>( seconds ) );
    }
} // namespace sw::editor
