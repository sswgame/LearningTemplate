#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/HandCraftFragment.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, HandCraft, ItemFragmentRegistration::of<HandCraftFragment>() );

    struct HandCraftFragment::QualityResult
    {
        HandCraftQuality _quality;
        hashed_string HandCraftFragment::* _pRecipeID;
        float32 HandCraftFragment::* _pRestore;
    };

    const HandCraftFragment::QualityResult* HandCraftFragment::findQualityResult( HandCraftQuality quality )
    {
        static constexpr QualityResult kArrResult[] = {
            {   HandCraftQuality::Good,    &HandCraftFragment::_goodRecipeID,    &HandCraftFragment::_goodRestore},
            {HandCraftQuality::Perfect, &HandCraftFragment::_perfectRecipeID, &HandCraftFragment::_perfectRestore},
        };
        for ( const QualityResult& row : kArrResult )
        {
            if ( row._quality == quality )
                return &row;
        }
        return nullptr;
    }

    const hashed_string& HandCraftFragment::findRecipe( HandCraftQuality quality ) const
    {
        static const hashed_string kNone{};
        const QualityResult*       pResult = findQualityResult( quality );
        return pResult != nullptr ? this->*pResult->_pRecipeID : kNone;
    }

    float32 HandCraftFragment::getRestore( HandCraftQuality quality ) const
    {
        const QualityResult* pResult = findQualityResult( quality );
        return pResult != nullptr ? this->*pResult->_pRestore : 0.0f;
    }

    bool HandCraft::start( const hashed_string& toolID, const HandCraftFragment& definition )
    {
        if ( definition._listAction.empty() || definition._listAction.size() != definition._listTime.size() )
        {
            SW_LOG_ERROR_ID( "HandCraft.BrokenDefinition", "HandCraft '%#': actions and times must be non-empty and of the same length", toolID.c_str() );
            return false;
        }
        _toolID       = toolID;
        _sinceAction  = 0.0f;
        _step         = 0;
        _failureCount = 0;
        _perfectCount = 0;
        return true;
    }

    void HandCraft::update( GameSeconds frameTime )
    {
        if ( isActive() )
            _sinceAction += frameTime.count();
    }

    optional<HandCraftQuality> HandCraft::act( const HandCraftFragment& definition, const hashed_string& action )
    {
        const int32 stepCount = static_cast<int32>( definition._listAction.size() );
        if ( isActive() == false || _step >= stepCount )
            return nullopt;

        const hashed_string perfectGrade( "Perfect" );
        TimingWindow        perfect;
        perfect._grade      = perfectGrade;
        perfect._earlyWidth = definition._perfectWindow;
        perfect._lateWidth  = definition._perfectWindow;
        TimingWindow good;
        good._grade      = hashed_string( "Good" );
        good._earlyWidth = definition._goodWindow;
        good._lateWidth  = definition._goodWindow;
        TimingJudge windows;
        windows.setWindows( vector<TimingWindow>{ perfect, good } );

        const TimingJudge::Result timing = windows.judge( definition._listTime[static_cast<size_t>( _step )], _sinceAction );
        const bool                bRight = definition._listAction[static_cast<size_t>( _step )] == action;
        if ( bRight == false || timing.isHit() == false )
            ++_failureCount;
        else if ( timing._pWindow->_grade == perfectGrade )
            ++_perfectCount;
        _sinceAction = 0.0f;
        if ( ++_step < stepCount )
            return nullopt;

        _toolID                 = hashed_string{};
        HandCraftQuality result = HandCraftQuality::Failed;
        if ( _perfectCount == stepCount )
            result = HandCraftQuality::Perfect;
        else if ( _failureCount <= definition._allowedFailures )
            result = HandCraftQuality::Good;
        return result;
    }
} // namespace sw
