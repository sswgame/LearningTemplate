#include "pch.h"

#include "Dev/Engine/World/Scene/SceneLoadTimeRegistry.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/World/Scene/ISceneLoadListener.h"

namespace sw
{
    namespace
    {
        /** @brief 로드 하나의 시작과, 끝났으면 걸린 시간입니다. */
        struct LoadTime
        {
            MonotonicNanoseconds _start{};
            optional<Duration>   _duration{};
        };

        /**
         * @class SceneLoadTimeRecorder
         * @brief 시작을 받지 못한 끝은 재지 않습니다(읽지 않고 되살린 하위 레벨, 도는 로드 사이에 구현이 걸린 경우).
         */
        class SceneLoadTimeRecorder final : public ISceneLoadListener
        {
        public:
            void onSceneLoadStarted( const SceneLoadQueue& queue ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapQueueToStart[&queue] = MonotonicClock::now();
            }

            void onSceneBuilt( const SceneLoadQueue& queue, const Scene& scene ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         found = _mapQueueToStart.find( &queue );
                if ( found == _mapQueueToStart.end() )
                    return;
                _mapSceneToTime[&scene] = LoadTime{ found->second, nullopt };
                _mapQueueToStart.erase( found );
            }

            void onSceneActivated( const Scene& scene ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         found = _mapSceneToTime.find( &scene );
                if ( found != _mapSceneToTime.end() )
                    found->second._duration = MonotonicClock::now() - found->second._start;
            }

            void onSceneDestroyed( const Scene& scene ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapSceneToTime.erase( &scene );
            }

            void onSubLevelLoadStarted( const SceneSubLevelSubsystem& subLevels, string_view name ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapOwnerToSubLevelTime[&subLevels][string{ name }] = LoadTime{ MonotonicClock::now(), nullopt };
            }

            void onSubLevelLoaded( const SceneSubLevelSubsystem& subLevels, string_view name ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         foundLevels = _mapOwnerToSubLevelTime.find( &subLevels );
                if ( foundLevels == _mapOwnerToSubLevelTime.end() )
                    return;
                const auto found = foundLevels->second.find( string{ name } );
                if ( found != foundLevels->second.end() )
                    found->second._duration = MonotonicClock::now() - found->second._start;
            }

            void onSubLevelsCleared( const SceneSubLevelSubsystem& subLevels ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapOwnerToSubLevelTime.erase( &subLevels );
            }

            optional<Duration> findSceneDuration( const Scene& scene ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         found = _mapSceneToTime.find( &scene );
                return found != _mapSceneToTime.end() ? found->second._duration : nullopt;
            }

            optional<Duration> findSubLevelDuration( const SceneSubLevelSubsystem& subLevels, string_view name ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         foundLevels = _mapOwnerToSubLevelTime.find( &subLevels );
                if ( foundLevels == _mapOwnerToSubLevelTime.end() )
                    return nullopt;
                const auto found = foundLevels->second.find( string{ name } );
                return found != foundLevels->second.end() ? found->second._duration : nullopt;
            }

        private:
            mutable mutex                                                                                         _mutex{};
            unordered_map<const SceneLoadQueue*, MonotonicNanoseconds> _mapQueueToStart                           SW_GUARDED_BY( _mutex ){}; ///< 아직 짓지 못한 로드
            unordered_map<const Scene*, LoadTime> _mapSceneToTime                                                 SW_GUARDED_BY( _mutex ){};
            unordered_map<const SceneSubLevelSubsystem*, unordered_map<string, LoadTime>> _mapOwnerToSubLevelTime SW_GUARDED_BY( _mutex ){}; ///< 뺀 이름은 모두 버릴 때까지 남는다
        };

        SceneLoadTimeRecorder s_sceneLoadTimeRecorder{};
#if defined( SW_DO_CHECKS )
        const EngineDevRegistration<&EngineDevTable::_sceneLoad>::AutoRegister s_sceneLoadTimeRecorderAutoRegister{ &s_sceneLoadTimeRecorder };
#endif
    } // namespace

    optional<Duration> SceneLoadTimeRegistry::findSceneLoadDuration( const Scene& scene )
    {
        return s_sceneLoadTimeRecorder.findSceneDuration( scene );
    }

    optional<Duration> SceneLoadTimeRegistry::findSubLevelLoadDuration( const SceneSubLevelSubsystem& subLevels, string_view name )
    {
        return s_sceneLoadTimeRecorder.findSubLevelDuration( subLevels, name );
    }
} // namespace sw
