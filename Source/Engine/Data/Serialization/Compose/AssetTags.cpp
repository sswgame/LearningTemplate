#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/ConditionRegistry.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

namespace sw
{
    /** @brief 태그 조건 `assetTag( 축.값 )` 의 칸입니다. 그냥 이름(`quality.low`)도 이 칸으로 읽는다. */
    REFLECT()
    struct AssetTagArgument
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetTagName _tag{};
    };

    namespace
    {
        /** @brief 조건 문맥(`GameplayContext`)에서 태그 조건이 읽는 칸입니다. */
        struct AssetTagSlot
        {
            using Type                      = const AssetTagSet;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "RTAG" );
        };

        struct AssetTagsInternal
        {
            static constexpr const utf8* kArrScreenValue[]      = { AssetTags::kRegularScreen, AssetTags::kCompactScreen };              ///< UI 뷰포트 너비가 `UIScaleSettings::_compactMaxWidth` 보다 좁으면 compact(`UISubsystem::syncScreenTags`)
            static constexpr const utf8* kArrOrientationValue[] = { AssetTags::kLandscapeOrientation, AssetTags::kPortraitOrientation }; ///< UI 뷰포트가 세로로 길면 portrait
            static constexpr const utf8* kArrTargetValue[]      = { AssetTags::kClientTarget, AssetTags::kServerTarget };                ///< 팩 쿠킹 대상(`PackCooker::CookParams::_buildTarget`)과 같은 둘

            /** @brief 축 표입니다. 순서는 오류 문장 · 편집기 목록의 순서입니다. */
            static constexpr AssetTagAxis kArrAxis[] = {
                {   AssetTags::kPlatformAxis, AssetTagTiming::Cook, AssetTagArity::Single,    AssetTagScope::Shared, static_cast<uint32>( SW_COUNT_OF( build::kArrPlatformID ) ), build::kArrPlatformID},
                {     AssetTags::kTargetAxis, AssetTagTiming::Cook, AssetTagArity::Single,    AssetTagScope::Shared,       static_cast<uint32>( SW_COUNT_OF( kArrTargetValue ) ),       kArrTargetValue},
                {                  "quality", AssetTagTiming::Load, AssetTagArity::Single, AssetTagScope::PerClient,                                                           0,               nullptr}, ///< 사용자 설정 `graphics.quality`(핸들러 `asset.tag`)
                {     AssetTags::kLocaleAxis, AssetTagTiming::Load, AssetTagArity::Single, AssetTagScope::PerClient,                                                           0,               nullptr}, ///< 현지화의 지금 언어
                {                   "region", AssetTagTiming::Load, AssetTagArity::Single,    AssetTagScope::Shared,                                                           0,               nullptr}, ///< 출시 지역(게임 코드가 넣는다)
                {      AssetTags::kLayerAxis, AssetTagTiming::Load,  AssetTagArity::Multi,    AssetTagScope::Shared,                                                           0,               nullptr}, ///< 켜진 씬 데이터 레이어(`SceneDataLayerSubsystem`)
                {                  "feature", AssetTagTiming::Load,  AssetTagArity::Multi,    AssetTagScope::Shared,                                                           0,               nullptr}, ///< 게임이 켜는 기능 태그(행사 · 계절)
                {                     "flag", AssetTagTiming::Load,  AssetTagArity::Multi,    AssetTagScope::Shared,                                                           0,               nullptr}, ///< 게임 플래그를 에셋에 비추는 태그(게임 코드가 켠다)
                {     AssetTags::kScreenAxis, AssetTagTiming::Load, AssetTagArity::Single, AssetTagScope::PerClient,       static_cast<uint32>( SW_COUNT_OF( kArrScreenValue ) ),       kArrScreenValue}, ///< 좁은 화면 재배치(UI 문서의 `_when="screen.compact"`)
                {AssetTags::kOrientationAxis, AssetTagTiming::Load, AssetTagArity::Single, AssetTagScope::PerClient,  static_cast<uint32>( SW_COUNT_OF( kArrOrientationValue ) ),  kArrOrientationValue}, ///< 가로 · 세로 배치
            };

            /** @brief 태그 조건입니다. 문맥의 태그 칸이 없으면 "모름" 이라 거짓입니다. */
            static bool hasTag( const GameplayContext& context, const AssetTagArgument& args )
            {
                const AssetTagSet* pTags = context.find<AssetTagSlot>();
                return pTags != nullptr && pTags->contains( args._tag.getTag() );
            }

            static string makeTag( string_view axisName, string_view value )
            {
                string tag{ axisName };
                tag += AssetTags::kSeparator;
                tag += value;
                return tag;
            }

            /** @brief @p value 가 @p axis 의 값으로 쓸 수 있는지 봅니다. 아니면 그 까닭(대상은 `축.값`)입니다. */
            static expected<void> validateValue( const AssetTagAxis& axis, string_view value )
            {
                if ( value.empty() || value.find( AssetTags::kSeparator ) != string_view::npos )
                    return unexpected( Error{ Error::Type::InvalidArgument, "not a value of the axis (empty, or it has the tag separator)", axis._pName }.appendDetail( "." ).appendDetail( value ) );
                if ( axis._ppValue == nullptr )
                    return {};
                for ( uint32 index = 0; index < axis._valueCount; ++index )
                {
                    if ( value == axis._ppValue[index] )
                        return {};
                }
                return unexpected( Error{ Error::Type::NotFound, "not one of the values of the axis", axis._pName }.appendDetail( "." ).appendDetail( value ) );
            }

            /** @brief @p value 가 @p axis 의 값이면 true, 아니면 `AssetTags.InvalidValue` 를 남기고 false 입니다. 태그를 바꾸는 입구 모두가 이 판정을 지난다. */
            [[nodiscard]] static bool acceptValue( const AssetTagAxis& axis, string_view value )
            {
                const expected<void> valid = validateValue( axis, value );
                if ( valid.has_value() )
                    return true;
                SW_LOG_ERROR_ID( "AssetTags.InvalidValue", "Asset tags not changed: %#", valid.error() );
                return false;
            }

            /** @brief 값 목록 @p listValue 를 모두 대조해 `축.값` 태그로 만듭니다. 하나라도 틀리면 오류를 남기고 false 이고 @p outListTag 는 쓰다 만 것이다. */
            [[nodiscard]] static bool tryMakeTags( const AssetTagAxis& axis, const vector<string>& listValue, vector<string>& outListTag )
            {
                for ( const string& value : listValue )
                {
                    if ( acceptValue( axis, value ) == false )
                        return false;
                    outListTag.push_back( makeTag( axis._pName, value ) );
                }
                return true;
            }

            /** @brief 축을 찾고 값 수가 @p arity 인지 봅니다. 틀리면 오류를 남기고 nullptr 입니다. */
            static const AssetTagAxis* findAxisFor( string_view axisName, AssetTagArity arity )
            {
                const AssetTagAxis* pAxis = AssetTagsInternal::findAxis( axisName );
                if ( pAxis == nullptr )
                {
                    SW_LOG_ERROR_ID( "AssetTags.UnknownAxis", "Asset tag axis '%#' does not exist", axisName );
                    return nullptr;
                }
                if ( pAxis->_arity != arity )
                {
                    SW_LOG_ERROR_ID( "AssetTags.WrongArity", "Asset tag axis '%#' holds %# - use %#", axisName, pAxis->_arity == AssetTagArity::Single ? "one value" : "several values",
                                     pAxis->_arity == AssetTagArity::Single ? "setAxisValue" : "setAxisValues / setTagActive" );
                    return nullptr;
                }
                return pAxis;
            }

            /** @brief 이름이 @p axisName 인 축입니다. 없으면 nullptr 입니다. */
            static const AssetTagAxis* findAxis( string_view axisName )
            {
                for ( const AssetTagAxis& axis : AssetTagsInternal::kArrAxis )
                {
                    if ( axisName == axis._pName )
                        return &axis;
                }
                return nullptr;
            }

            /** @brief 축 이름을 표 순서대로 뒤에 붙입니다(오류 문장 · 편집기 목록). */
            static void collectAxisNames( vector<string>& outListName )
            {
                for ( const AssetTagAxis& axis : AssetTagsInternal::kArrAxis )
                {
                    outListName.emplace_back( axis._pName );
                }
            }
        };
    } // namespace

    SW_CONDITION( assetTag, AssetTagArgument, &AssetTagsInternal::hasTag );

    bool AssetTagName::assign( string_view text )
    {
        const string_view trimmed = StringUtil::trim( text );
        if ( trimmed.empty() )
        {
            *this = AssetTagName{};
            return true;
        }
        expected<AssetTagName> tag = AssetTags::resolveTag( trimmed );
        if ( tag.has_value() == false )
        {
            vector<string> listAxis;
            AssetTagsInternal::collectAxisNames( listAxis );
            SW_LOG_ERROR_ID( "AssetTags.InvalidTag", "'%#' 는 에셋 태그(축.값)가 아니다: %# (축: %#)", trimmed, tag.error(), StringUtil::join( listAxis, ", " ).c_str() );
            return false;
        }
        *this = std::move( *tag );
        return true;
    }

    AssetTagSet::AssetTagSet()
        : _listTag{}
        , _bCaptured{ SW_FALSE }
    {
    }

    bool AssetTagSet::operator==( const AssetTagSet& other ) const
    {
        if ( _bCaptured == SW_TRUE || other._bCaptured == SW_TRUE )
            AssetReadTrace::recordContextRead( AssetReadTrace::kAllTagsKey );
        return _listTag == other._listTag;
    }

    const vector<string>& AssetTagSet::getTags() const
    {
        if ( _bCaptured == SW_TRUE )
            AssetReadTrace::recordContextRead( AssetReadTrace::kAllTagsKey );
        return _listTag;
    }

    bool AssetTagSet::contains( string_view tag ) const
    {
        if ( _bCaptured == SW_TRUE )
            AssetReadTrace::recordContextRead( tag );
        return VectorUtil::contains( _listTag, tag );
    }

    bool AssetTagSet::contains( string_view axisName, string_view value ) const
    {
        return contains( AssetTagsInternal::makeTag( axisName, value ) );
    }

    void AssetTagSet::add( string_view tag )
    {
        if ( VectorUtil::contains( _listTag, tag ) )
            return; // 쓰기는 묻는 것이 아니다 — 읽기 기록에 남기지 않는다
        _listTag.emplace_back( tag );
        VectorUtil::sort( _listTag );
    }

    void AssetTagSet::add( string_view axisName, string_view value )
    {
        add( AssetTagsInternal::makeTag( axisName, value ) );
    }

    void AssetTagSet::remove( string_view tag )
    {
        (void)VectorUtil::removeIf( _listTag, [tag]( const string& existing )
        { return existing == tag; } );
    }

    void AssetTagSet::removeAxis( string_view axisName )
    {
        (void)VectorUtil::removeIf( _listTag, [axisName]( const string& existing )
        {
            string_view existingAxis;
            string_view value;
            return StringUtil::trySplitOnce( existing, AssetTags::kSeparator, existingAxis, value ) && existingAxis == axisName;
        } );
    }

    void AssetTagSet::overrideAxes( const AssetTagSet& overrideTags )
    {
        for ( const string& tag : overrideTags._listTag )
        {
            string_view axisName;
            string_view value;
            const bool  bTag = StringUtil::trySplitOnce( tag, AssetTags::kSeparator, axisName, value );
            SW_ASSERT( bTag && "a resource tag is axis.value" );
            removeAxis( axisName );
            add( tag );
        }
    }

    bool AssetTags::TagTest::evaluate( const AssetTagSet& tags ) const
    {
        GameplayContext context;
        context.set<AssetTagSlot>( &tags );
        return _expr.evaluate( context );
    }

    const AssetTagAxis* AssetTags::findAxisOfTag( string_view tag )
    {
        string_view axisName;
        string_view value;
        const bool  bSplit     = StringUtil::trySplitOnce( tag, AssetTags::kSeparator, axisName, value );
        const bool  bEmptyPart = axisName.empty() || value.empty();
        if ( bSplit == false || bEmptyPart )
            return nullptr;
        return AssetTagsInternal::findAxis( axisName );
    }

    expected<AssetTagName> AssetTags::resolveTag( string_view tag )
    {
        const AssetTagAxis* pAxis = findAxisOfTag( tag );
        if ( pAxis == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "not axis.value of a known axis", tag } );
        const expected<void> valid = AssetTagsInternal::validateValue( *pAxis, tag.substr( string_view( pAxis->_pName ).size() + 1 ) );
        if ( valid.has_value() == false )
            return unexpected( valid.error() );
        return AssetTagName{ tag, *pAxis };
    }

    bool AssetTags::setAxisValue( string_view axisName, string_view value )
    {
        const AssetTagAxis* pAxis = AssetTagsInternal::findAxisFor( axisName, AssetTagArity::Single );
        if ( pAxis == nullptr )
            return false;
        if ( value.empty() == false && AssetTagsInternal::acceptValue( *pAxis, value ) == false )
            return false;
        const string tag = value.empty() ? string{} : AssetTagsInternal::makeTag( axisName, value );
        mutateStored( [axisName, &tag]( AssetTagSet& stored )
        {
            stored.removeAxis( axisName );
            if ( tag.empty() == false )
                stored.add( tag );
        } );
        return true;
    }

    bool AssetTags::setTagActive( string_view axisName, string_view value, bool bActive )
    {
        const AssetTagAxis* pAxis = AssetTagsInternal::findAxisFor( axisName, AssetTagArity::Multi );
        if ( pAxis == nullptr )
            return false;
        if ( AssetTagsInternal::acceptValue( *pAxis, value ) == false )
            return false;
        const string tag = AssetTagsInternal::makeTag( axisName, value );
        mutateStored( [bActive, &tag]( AssetTagSet& stored )
        {
            if ( bActive )
                stored.add( tag );
            else
                stored.remove( tag );
        } );
        return true;
    }

    AssetTags::AssetTags( AssetComposition& composition )
        : _composition{ composition }
        , _mutex{}
        , _storedTags{}
        , _listContribution{}
        , _tags{}
        , _contributionIDAllocator{}
        , _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &AssetTags::releaseContribution, this ) }
    {
    }

    AssetTags::~AssetTags() = default;

    bool AssetTags::setAxisTags( const AssetTagSet& tags )
    {
        for ( const string& tag : tags.getTags() )
        {
            string_view axisName;
            string_view value;
            if ( StringUtil::trySplitOnce( tag, AssetTags::kSeparator, axisName, value ) == false )
            {
                SW_LOG_ERROR_ID( "AssetTags.NotATag", "Asset tag '%#' is not axis.value - tags not set", tag );
                return false;
            }
            const AssetTagAxis* pAxis = AssetTagsInternal::findAxisFor( axisName, AssetTagArity::Single );
            if ( pAxis == nullptr || AssetTagsInternal::acceptValue( *pAxis, value ) == false )
                return false;
        }
        mutateStored( [&tags]( AssetTagSet& stored )
        { stored.overrideAxes( tags ); } );
        return true;
    }

    AssetTagSet AssetTags::capture() const
    {
        scoped_lock<mutex> lock{ _mutex };
        AssetTagSet        tags = _tags;
        tags._bCaptured         = SW_TRUE; // 이 사본에 묻는 것이 읽기 기록에 남는다(`AssetTagSet::contains`)
        return tags;
    }

    AssetTagSet AssetTags::captureWith( const AssetTagSet& overrideTags ) const
    {
        AssetTagSet tags = capture();
        tags.overrideAxes( overrideTags );
        return tags;
    }

    AssetTagSet AssetTags::exchange( const AssetTagSet& tags )
    {
        AssetTagSet previous;
        mutateStored( [&tags, &previous]( AssetTagSet& stored )
        {
            previous = stored;
            stored   = tags;
        } );
        return previous;
    }

    template <typename TMutate>
    void AssetTags::mutateStored( const TMutate& mutate )
    {
        vector<string> listChanged;
        {
            scoped_lock<mutex> lock{ _mutex };
            mutate( _storedTags );
            _storedTags._bCaptured = SW_FALSE; // 뜬 사본을 넣어도 든 값은 뜬 사본이 아니다
            listChanged            = rebuildTags();
        }
        if ( listChanged.empty() == false )
            _composition.notifyTagsChanged( listChanged );
    }

    vector<string> AssetTags::rebuildTags()
    {
        AssetTagSet next = _storedTags;
        for ( const Contribution& contribution : _listContribution )
        {
            for ( const string& tag : contribution._listTag )
            {
                next.add( tag );
            }
        }
        vector<string> listChanged;
        for ( const string& tag : _tags.getTags() )
        {
            if ( next.contains( tag ) == false )
                listChanged.push_back( tag );
        }
        for ( const string& tag : next.getTags() )
        {
            if ( _tags.contains( tag ) == false )
                listChanged.push_back( tag );
        }
        _tags = std::move( next );
        return listChanged;
    }

    Subscription AssetTags::addAxisValues( string_view axisName, const vector<string>& listValue )
    {
        const AssetTagAxis* pAxis = AssetTagsInternal::findAxisFor( axisName, AssetTagArity::Multi );
        if ( pAxis == nullptr || listValue.empty() )
            return {};
        Contribution contribution;
        if ( AssetTagsInternal::tryMakeTags( *pAxis, listValue, contribution._listTag ) == false )
            return {};
        vector<string> listChanged;
        uint64         id{ 0 };
        {
            scoped_lock<mutex> lock{ _mutex };
            id               = _contributionIDAllocator.allocate();
            contribution._id = id;
            _listContribution.push_back( std::move( contribution ) );
            listChanged = rebuildTags();
        }
        Subscription subscription = _subscriptionTarget.makeSubscription( id );
        if ( listChanged.empty() == false )
            _composition.notifyTagsChanged( listChanged );
        return subscription;
    }

    void AssetTags::releaseContribution( uint64 id )
    {
        vector<string> listChanged;
        {
            scoped_lock<mutex> lock{ _mutex };
            (void)VectorUtil::removeIf( _listContribution, [id]( const Contribution& contribution )
            { return contribution._id == id; } );
            listChanged = rebuildTags();
        }
        if ( listChanged.empty() == false )
            _composition.notifyTagsChanged( listChanged );
    }

    bool AssetTags::readTest( const XMLNode& when, const XMLNode& element, string_view sourceName, TagTest& outTest )
    {
        const utf8* pTest = when.findAttribute( DataInheritance::kIfAttribute );
        if ( pTest == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetCondition.NoTest", "'%#': <%#> in <%#> has no %#", sourceName, DataInheritance::kWhenElement, element.getName(), DataInheritance::kIfAttribute );
            return false;
        }
        return compileTest( pTest, sourceName, outTest );
    }

    bool AssetTags::compileTest( string_view text, string_view sourceName, TagTest& outTest )
    {
        outTest = TagTest{};
        if ( StringUtil::trim( text ).empty() )
        {
            SW_LOG_ERROR_ID( "AssetCondition.Invalid", "%#: an asset condition has an empty test - write the tags it asks for", sourceName );
            return false;
        }
        TagTest              compiled;
        const expected<void> read = ConditionExpr::tryCompile( text, compiled._expr, ConditionNameResolver::only( kConditionName ) );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetCondition.Invalid2", "%#: invalid asset condition '%#': %#", sourceName, text, read.error().detail() );
            return false;
        }
        // 대조는 끝났다(`only` 가 다른 조건을, `AssetTagName` 이 축 · 값을 막았다). 여기서는 로드 축 태그만 모은다.
        compiled._expr.forEachCall( [&]( ConditionFunction /*function*/, const void* pArgs )
        {
            const AssetTagName& tag = static_cast<const AssetTagArgument*>( pArgs )->_tag;
            if ( tag.getAxis()->_timing == AssetTagTiming::Load )
            {
                compiled._timing = AssetTagTiming::Load;
                VectorUtil::addUnique( compiled._listLoadTag, tag.getTag() );
            }
        } );
        outTest = std::move( compiled );
        return true;
    }
} // namespace sw

#include "AssetTags.cpp.gen.inl"
