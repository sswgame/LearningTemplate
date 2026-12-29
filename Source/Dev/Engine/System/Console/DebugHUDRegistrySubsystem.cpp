#include "pch.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        struct DebugHUDRegistrySubsystemInternal
        {
            /** @brief 이보다 긴 프레임(30 FPS 아래)은 끊김으로 남깁니다. */
            static constexpr Duration kHitchDuration = Duration::fromMicroseconds( 33400 );
            /** @brief 명령 `hud` 의 낱말이라 섹션 이름으로 쓰지 않는 것입니다(켬 · 끔 철자는 `isReservedName` 이 불리언 표로 따로 막는다). */
            static constexpr const utf8* kArrReservedName[] = { "list", "corner", "opacity", "window" };

            /** @brief 섹션 상태 글(`hud a -b`)의 낱말 구분자입니다. 섹션 이름에는 올 수 없다. */
            static constexpr string_view kSeparators = " ,\t";

            /** @brief 단어 @p token 이 @p name 의 것이면 true 이고, 켬과 끔을 @p outbShown 에 씁니다. */
            static bool matchesToken( string_view token, string_view name, bool& outbShown )
            {
                const bool        bOff     = token.empty() == false && token[0] == '-';
                const string_view bareName = bOff ? token.substr( 1 ) : token;
                if ( StringUtil::equals( bareName, name, TextCase::IgnoreCase ) == false )
                    return false;
                outbShown = bOff == false;
                return true;
            }

            /** @brief @p name 이 명령의 예약어라 섹션 이름으로 쓸 수 없으면 true 입니다. */
            static bool isReservedName( string_view name )
            {
                bool bIgnoredValue{ false };
                if ( StringUtil::tryParseBool( name, bIgnoredValue ) ) // `hud <낱말>` 의 첫 낱말은 불리언 철자 표(on · off · 1 · true …)로 먼저 읽히므로 섹션 이름이 될 수 없다
                    return true;
                for ( const utf8* pReserved : DebugHUDRegistrySubsystemInternal::kArrReservedName )
                {
                    if ( StringUtil::equals( name, pReserved, TextCase::IgnoreCase ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    DebugHUDSectionWriter::DebugHUDSectionWriter( const SceneIterationKey& /*key*/ )
        : _listLine{}
        , _listGraph{}
        , _graphMax{ 0.0f }
        , _lineCount{ 0 }
        , _lineLimit{ kNoLineLimit }
        , _skippedLineCount{ 0 }
        , _bShowAllLines{ SW_FALSE }
    {
    }

    SceneIterationKey DebugHUDSectionWriter::getSceneIterationKey() const
    {
        return DevSceneIterationAccess::getKey();
    }

    void DebugHUDSectionWriter::reset()
    {
        _lineCount        = 0;
        _lineLimit        = kNoLineLimit;
        _skippedLineCount = 0;
        _listGraph.clear();
        _graphMax = 0.0f;
    }

    void DebugHUDSectionWriter::setRemainingLineLimit( uint32 maxLines )
    {
        _lineLimit        = _bShowAllLines != SW_FALSE ? kNoLineLimit : _lineCount + maxLines;
        _skippedLineCount = 0;
    }

    void DebugHUDSectionWriter::addLine( string_view label, string_view value, DebugHUDLineStyle style )
    {
        if ( _lineCount < _lineLimit )
        {
            storeLine( label, value, style );
            return;
        }
        // 넘친 줄은 상한 바로 뒤 한 칸에 남은 수로 다시 적는다
        ++_skippedLineCount;
        fixed_string<constant::buffer::kMax32> more;
        formatstring( more, "%# more", _skippedLineCount );
        _lineCount = _lineLimit;
        storeLine( "...", more.view(), DebugHUDLineStyle::Neutral );
    }

    void DebugHUDSectionWriter::addObjectLine( string_view label, string_view value, GameObjectHandle object )
    {
        addLine( label, value );
        if ( _skippedLineCount == 0 && _lineCount > 0 )
            _listLine[_lineCount - 1]._object = object;
    }

    void DebugHUDSectionWriter::storeLine( string_view label, string_view value, DebugHUDLineStyle style )
    {
        if ( _lineCount == _listLine.size() )
            _listLine.emplace_back();
        DebugHUDLine& line = _listLine[_lineCount];
        line._label.assign( label.data(), label.size() );
        line._value.assign( value.data(), value.size() );
        line._style  = style;
        line._object = GameObjectHandle{};
        ++_lineCount;
    }

    void DebugHUDSectionWriter::addGraph( const float32* pValue, uint32 count, float32 maxValue )
    {
        _listGraph.assign( pValue, pValue + count );
        _graphMax = maxValue;
    }

    DebugHUDRegistrySubsystem::DebugHUDRegistrySubsystem()
        : _mutex{}
        , _revision{ 0 }
        , _target{}
        , _listRenderHidden{}
        , _listBudget{}
        , _listFrameSecond{}
        , _listHitch{}
        , _frameNumber{ 0 }
        , _registration{ "DebugHUDRegistrySubsystem", RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase,
                         SW_DELEGATE_METHOD( RegistrationList<const DebugHUDSectionRegistration>::ReleaseFunction, &DebugHUDRegistrySubsystem::releaseEntry, this ) }
    {
    }

    Subscription DebugHUDRegistrySubsystem::subscribeEntry( const DebugHUDSectionRegistration* pRegistration )
    {
        const auto getName = []( const DebugHUDSectionRegistration& registration )
        { return registration._pName; };
        const auto hasBody = []( const DebugHUDSectionRegistration& registration )
        { return registration._pFunc != nullptr || registration._pDrawFunc != nullptr || registration._pWatchGroup != nullptr; };
        if ( RegistrationUtil::validate( pRegistration, "Debug HUD section", getName, hasBody ) == false )
            return {};
        const string_view name          = pRegistration->_pName;
        const bool        bHasSeparator = name[0] == '-' || name.find_first_of( DebugHUDRegistrySubsystemInternal::kSeparators ) != string_view::npos;
        if ( bHasSeparator || DebugHUDRegistrySubsystemInternal::isReservedName( name ) )
        {
            SW_LOG_WARNING_ID( "DebugHUDSubsystem.DebugHUDSectionReserved", "Debug HUD section '%#' has a reserved name or a separator - the registration is ignored", pRegistration->_pName );
            return {};
        }
        Subscription subscription;
        {
            const ScopedDeferredLog deferredLog; // 잠금은 잎이다 — 거절 로그는 놓은 뒤에 쓴다
            scoped_lock<mutex>      lock{ _mutex };
            subscription = _registration.subscribe( pRegistration, "Debug HUD section", name, pRegistration->_order );
            if ( subscription.isActive() )
                ++_revision;
        }
        return subscription;
    }

    void DebugHUDRegistrySubsystem::releaseEntry( const DebugHUDSectionRegistration* pRegistration )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _registration.remove( pRegistration ) )
            ++_revision;
    }

    const DebugHUDSectionRegistration* DebugHUDRegistrySubsystem::findSection( string_view name ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _registration.findByName( name );
    }

    vector<const DebugHUDSectionRegistration*> DebugHUDRegistrySubsystem::getSections() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _registration.getItems();
    }

    uint64 DebugHUDRegistrySubsystem::getRevision() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _revision;
    }

    void DebugHUDRegistrySubsystem::setTarget( GameObjectHandle target )
    {
        scoped_lock<mutex> lock{ _mutex };
        _target = target;
    }

    GameObjectHandle DebugHUDRegistrySubsystem::getTarget() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _target;
    }

    void DebugHUDRegistrySubsystem::addRenderHidden( GameObjectHandle object )
    {
        scoped_lock<mutex> lock{ _mutex };
        _listRenderHidden.push_back( object );
    }

    vector<GameObjectHandle> DebugHUDRegistrySubsystem::takeRenderHidden()
    {
        scoped_lock<mutex> lock{ _mutex };
        return std::exchange( _listRenderHidden, {} );
    }

    void DebugHUDRegistrySubsystem::recordFrameSeconds( float32 seconds )
    {
        scoped_lock<mutex> lock{ _mutex };
        ++_frameNumber;
        if ( _listFrameSecond.size() >= kFrameHistoryCount )
            VectorUtil::removeAt( _listFrameSecond, 0 );
        _listFrameSecond.push_back( seconds );
        if ( seconds <= DebugHUDRegistrySubsystemInternal::kHitchDuration.toSecondsFloat32() )
            return;
        if ( _listHitch.size() >= kMaxHitchCount )
            VectorUtil::removeAt( _listHitch, 0 );
        _listHitch.push_back( FrameHitch{ _frameNumber, seconds } );
    }

    uint32 DebugHUDRegistrySubsystem::copyFrameHistory( float32 ( &arrSecond )[kFrameHistoryCount] ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( size_t index = 0; index < _listFrameSecond.size(); ++index )
        {
            arrSecond[index] = _listFrameSecond[index];
        }
        return static_cast<uint32>( _listFrameSecond.size() );
    }

    vector<DebugHUDRegistrySubsystem::FrameHitch> DebugHUDRegistrySubsystem::getHitches() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _listHitch;
    }

    void DebugHUDRegistrySubsystem::setBudget( string_view section, string_view label, float32 maxValue )
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( DebugHUDBudgetEntry& budget : _listBudget )
        {
            if ( string_view( budget._section ) == section && StringUtil::equals( budget._label, label, TextCase::IgnoreCase ) )
            {
                budget._maxValue = maxValue;
                return;
            }
        }
        _listBudget.push_back( DebugHUDBudgetEntry{ string( section ), string( label ), maxValue } );
    }

    void DebugHUDRegistrySubsystem::clearBudgets()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listBudget.clear();
    }

    optional<float32> DebugHUDRegistrySubsystem::parseValueNumber( string_view value )
    {
        float32 number{ 0.0f };
        if ( StringUtil::parseFloat( value.substr( 0, value.find( ' ' ) ), number ) == false )
            return nullopt;
        return number;
    }

    bool DebugHUDRegistrySubsystem::isOverBudget( string_view section, string_view label, string_view value ) const
    {
        const optional<float32> number = parseValueNumber( value );
        if ( number.has_value() == false )
            return false;
        scoped_lock<mutex> lock{ _mutex };
        for ( const DebugHUDBudgetEntry& budget : _listBudget )
        {
            if ( string_view( budget._section ) == section && StringUtil::equals( budget._label, label, TextCase::IgnoreCase ) )
                return *number > budget._maxValue;
        }
        return false;
    }

    bool DebugHUDSectionState::isSectionShown( string_view stateText, const DebugHUDSectionRegistration& registration )
    {
        bool        bShown = registration.hasFlag( DebugHUDSectionFlag::DefaultOn );
        size_t      offset = 0;
        string_view token{};
        while ( StringUtil::takeToken( stateText, offset, DebugHUDRegistrySubsystemInternal::kSeparators, StringUtil::kSplitDropEmpty, token ) )
        {
            bool bTokenShown = false;
            if ( DebugHUDRegistrySubsystemInternal::matchesToken( token, registration._pName, bTokenShown ) )
                bShown = bTokenShown;
        }
        return bShown;
    }

    string DebugHUDSectionState::makeStateText( string_view stateText, string_view name, bool bShown, bool bDefaultShown )
    {
        string      result;
        size_t      offset = 0;
        string_view token{};
        while ( StringUtil::takeToken( stateText, offset, DebugHUDRegistrySubsystemInternal::kSeparators, StringUtil::kSplitDropEmpty, token ) )
        {
            bool bTokenShown = false;
            if ( DebugHUDRegistrySubsystemInternal::matchesToken( token, name, bTokenShown ) )
                continue;
            if ( result.empty() == false )
                result += ' ';
            result.append( token.data(), token.size() );
        }
        if ( bShown == bDefaultShown )
            return result;
        if ( result.empty() == false )
            result += ' ';
        if ( bShown == false )
            result += '-';
        result.append( name.data(), name.size() );
        return result;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( DebugHUDRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( DebugHUDRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
