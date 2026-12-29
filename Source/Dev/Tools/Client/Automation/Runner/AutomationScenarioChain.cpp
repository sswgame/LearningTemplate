#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AutomationScenarioChainInternal
        {
            /**
             * @brief 진행 중인 단계가 없을 때 돌려주는 빈 경로입니다.
             * @details 이미지 적재 때 선다 — 함수 안 정적 변수면 처음 부른 때(기준선 뒤)에 Debug STL 프록시를 잡아 종료 누수 보고에 남는다.
             */
            static inline const string s_emptyPath{};
        };
    } // namespace

    AutomationScenarioChain::AutomationScenarioChain()
        : _listPath{}
        , _listFailedStageLine{}
        , _listRepeatCount{}
        , _repeatedFailureLine{}
        , _repeatedFailureLimit{ 0 }
        , _stageIndex{ 0 }
        , _skippedStageCount{ 0 }
        , _failedStageCount{ 0 }
        , _skippedResultCount{ 0 }
        , _firstNonPassResult{ AutomationResult::Passed }
        , _finalResult{ AutomationResult::Running }
        , _failurePolicy{ ScenarioFailurePolicy::StopAtFailure }
        , _bBegun{ SW_FALSE }
        , _bFinished{ SW_FALSE }
    {
    }

    vector<string> AutomationScenarioChain::splitList( string_view text )
    {
        return StringUtil::splitToStrings( text, ",", StringUtil::kSplitTrimDropEmpty );
    }

    AbsolutePath AutomationScenarioChain::makeStageReportPath( const AbsolutePath& reportPath, size_t stageIndex, size_t stageCount )
    {
        if ( reportPath.empty() || stageCount <= 1 )
            return reportPath;
        // 확장자 앞에 단계 번호를 넣는다(폴더 이름의 점은 FileUtil 이 확장자로 읽지 않는다).
        StringBuilder<constant::buffer::kMax64> suffix;
        suffix.appendFormat( ".%#%#", static_cast<uint64>( stageIndex + 1 ), PathUtil::getExtension( reportPath.str() ) );
        return reportPath.removeExtension().appendSuffix( suffix.view() );
    }

    vector<string> AutomationScenarioChain::removePassedStages( const vector<string>& listPath, const vector<string>& listPassed, vector<string>& outListRemoved )
    {
        vector<string> listKept;
        for ( size_t index = 0; index < listPath.size(); ++index )
        {
            const bool bPassed = index > 0 && VectorUtil::contains( listPassed, listPath[index] );
            if ( bPassed )
                outListRemoved.push_back( listPath[index] );
            else
                listKept.push_back( listPath[index] );
        }
        return listKept;
    }

    expected<string> AutomationScenarioChain::applyPassedStageFile( string_view scenarioList )
    {
        string filePath;
        if ( Process::tryReadEnvironmentNonEmpty( kScenarioSkipFileVariable, filePath ) == false )
            return string( scenarioList );
        const optional<AbsolutePath> path = AbsolutePath::tryMake( filePath );
        if ( path.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "SW_SCENARIO_SKIP_FILE must be an absolute path", filePath } );
        string text;
        if ( FileUtil::readTextFile( *path, text ).has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "could not read the SW_SCENARIO_SKIP_FILE list", filePath } );
        vector<string> listPassed;
        StringUtil::forEachLine( text, [&listPassed]( string_view line )
        {
            const string_view trimmed = StringUtil::trim( line );
            if ( trimmed.empty() == false )
                listPassed.emplace_back( trimmed );
        } );
        vector<string>       listRemoved;
        const vector<string> listKept = removePassedStages( splitList( scenarioList ), listPassed, listRemoved );
        for ( const string& removed : listRemoved )
        {
            SW_LOG_INFO_ID( "AutomationScenarioChain.StageAlreadyPassed", "[Scenario] chain stage skipped - already passed: %# (%#)", removed.c_str(), kScenarioSkipFileVariable );
        }
        return StringUtil::join( listKept, "," );
    }

    void AutomationScenarioChain::begin( vector<string> listPath, ScenarioFailurePolicy failurePolicy, uint32 repeatedFailureLimit )
    {
        SW_ASSERT( repeatedFailureLimit > 0 ); // 정책 읽기(`AutomationRunPolicy::load` 의 `Min = 1`)가 1 이상을 보장한다
        *this                 = AutomationScenarioChain{};
        _listPath             = std::move( listPath );
        _repeatedFailureLimit = repeatedFailureLimit;
        _failurePolicy        = failurePolicy;
        _bBegun               = SW_TRUE;
        _bFinished            = _listPath.empty();
        _finalResult          = _listPath.empty() ? AutomationResult::Passed : AutomationResult::Running;
    }

    void AutomationScenarioChain::repeatCurrentStage( size_t count )
    {
        if ( isActive() == false )
            return;
        const string path = _listPath[_stageIndex]; // 끼우는 동안 목록이 옮겨질 수 있어 사본을 쓴다
        _listPath.insert( _listPath.begin() + static_cast<ptrdiff_t>( _stageIndex + 1 ), count, path );
    }

    const string& AutomationScenarioChain::getCurrentPath() const
    {
        return _stageIndex < _listPath.size() && _bFinished == false ? _listPath[_stageIndex] : AutomationScenarioChainInternal::s_emptyPath;
    }

    bool AutomationScenarioChain::onStageEnded( const AutomationRunResult& runResult, string_view scenarioName )
    {
        if ( isActive() == false )
            return false;
        const AutomationResult result = runResult.getResult();
        if ( runResult.isFailure() )
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( _listFailedStageLine, "%#/%# %#: %#", static_cast<uint64>( _stageIndex + 1 ), static_cast<uint64>( _listPath.size() ), scenarioName, runResult.describe() );
        const bool bHasNext              = _stageIndex + 1 < _listPath.size();
        const bool bRepeatedStop         = runResult.isFailure() && recordRepeat( runResult );
        const bool bContinueAfterFailure = _failurePolicy == ScenarioFailurePolicy::KeepGoing;
        if ( bContinueAfterFailure && result == AutomationResult::Skipped )
        {
            ++_skippedResultCount; // 이 단계만 못 돈 것이다 — 실패가 아니고 뒤 단계는 돈다
        }
        else if ( result != AutomationResult::Passed )
        {
            ++_failedStageCount;
            if ( _firstNonPassResult == AutomationResult::Passed )
                _firstNonPassResult = result;
            const bool bChainStops = bContinueAfterFailure == false || bHasNext == false || bRepeatedStop;
            if ( bChainStops )
            {
                _bFinished         = SW_TRUE;
                _finalResult       = _firstNonPassResult;
                _skippedStageCount = _listPath.size() - _stageIndex - 1;
                return false;
            }
        }
        if ( bHasNext )
        {
            ++_stageIndex;
            return true;
        }
        _bFinished = SW_TRUE;
        // 실패가 없고 모든 단계가 건너뜀이면 체인도 건너뜀이다(돌린 것이 하나도 없다).
        _finalResult = _firstNonPassResult != AutomationResult::Passed ? _firstNonPassResult
                     : _skippedResultCount == _listPath.size()         ? AutomationResult::Skipped
                                                                       : AutomationResult::Passed;
        return false;
    }

    bool AutomationScenarioChain::onWindowClosed( const AutomationRunResult& runResult, string_view scenarioName )
    {
        if ( onStageEnded( runResult, scenarioName ) == false )
            return false;
        _bFinished         = SW_TRUE;
        _skippedStageCount = _listPath.size() - _stageIndex; // 번호는 이미 돌리지 못한 첫 단계를 가리킨다
        _finalResult       = _firstNonPassResult != AutomationResult::Passed ? _firstNonPassResult : AutomationResult::Failed;
        return true;
    }

    bool AutomationScenarioChain::recordRepeat( const AutomationRunResult& runResult )
    {
        if ( runResult.getRepeatKey().empty() )
            return false;
        StringBuilder<constant::buffer::kMax256> keyBuilder;
        keyBuilder.appendFormat( "%# %#", EnumNameCache::getEnumName( runResult.getFailureType() ), runResult.getRepeatKey() );
        const string key    = keyBuilder.toString();
        RepeatCount* pFound = nullptr;
        for ( RepeatCount& repeat : _listRepeatCount )
        {
            if ( repeat._key == key )
                pFound = &repeat;
        }
        if ( pFound == nullptr )
        {
            _listRepeatCount.push_back( RepeatCount{ key, 0 } );
            pFound = &_listRepeatCount.back();
        }
        ++pFound->_count;
        if ( pFound->_count < _repeatedFailureLimit )
            return false;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "%# - %# x%#", EnumNameCache::getEnumName( AutomationFailureType::RepeatedFailure ), key, pFound->_count );
        _repeatedFailureLine = line.toString();
        line.append( " - chain stopped" );
        _listFailedStageLine.emplace_back( line.view() );
        return true;
    }

    string AutomationScenarioChain::describeStageEnd( size_t stageIndex, const AutomationRunResult& runResult, string_view scenarioName ) const
    {
        const AutomationResult                   result = runResult.getResult();
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "chain stage %#/%# %# (%#)", static_cast<uint64>( stageIndex + 1 ), static_cast<uint64>( _listPath.size() ), EnumNameCache::getEnumName( result ), scenarioName );
        // 진 단계 · 건너뛴 단계는 판정 값 한 줄이 까닭이다 — 끝 단계 이름이 까닭으로 남는 길이 없다.
        const string line = runResult.describe();
        if ( line.empty() == false )
            text.appendFormat( ": %#", line );
        if ( result != AutomationResult::Passed && _skippedStageCount > 0 )
            text.appendFormat( " - %# later stage(s) skipped", _skippedStageCount );
        const bool bStoppedOnRepeat = _repeatedFailureLine.empty() == false && _bFinished == SW_TRUE;
        if ( result != AutomationResult::Passed && bStoppedOnRepeat )
            text.appendFormat( " - %#", _repeatedFailureLine );
        return text.toString();
    }
} // namespace sw
