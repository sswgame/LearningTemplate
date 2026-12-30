#include "pch.h"

#include "Dev/Engine/World/Object/GameObject/ExternalObjectPoolRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/IObjectPoolListener.h"

namespace sw
{
    namespace
    {
        /**
         * @class ExternalObjectPoolRecorder
         * @brief 풀은 키로 가립니다. 빈 풀의 줄은 지우고 키는 풀이 그대로 든다.
         */
        class ExternalObjectPoolRecorder final : public IObjectPoolListener
        {
        public:
            void onPoolChanged( const GameObjectManager& manager, string_view name, uint32 usedCount, uint32 idleCount, uint64& inoutKey ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _lastKey     = MathUtil::max( _lastKey, inoutKey ); // 다시 올라온 모듈은 0 부터 매긴다. 풀이 이미 든 키를 다시 주지 않는다
                size_t index = 0;
                while ( index < _listPool.size() && _listPool[index]._key != inoutKey )
                {
                    ++index;
                }
                if ( usedCount == 0 && idleCount == 0 )
                {
                    if ( index < _listPool.size() )
                        VectorUtil::removeAtSwap( _listPool, index );
                    return;
                }
                if ( index == _listPool.size() )
                {
                    if ( inoutKey == 0 )
                        inoutKey = ++_lastKey;
                    _listPool.push_back( ExternalPool{
                        &manager, inoutKey, ObjectPoolUsage{ string{ name }, 0, 0, 0 }
                    } );
                }
                _listPool[index]._pManager             = &manager;
                _listPool[index]._usage._usedCount     = usedCount;
                _listPool[index]._usage._capacityCount = uint64{ usedCount } + idleCount;
            }

            void onManagerDestroyed( const GameObjectManager& manager ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                VectorUtil::removeIf( _listPool, [&manager]( const ExternalPool& pool )
                { return pool._pManager == &manager; } );
            }

            void appendPoolUsage( const GameObjectManager& manager, vector<ObjectPoolUsage>& inoutListUsage ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                for ( const ExternalPool& pool : _listPool )
                {
                    if ( pool._pManager == &manager )
                        inoutListUsage.push_back( pool._usage );
                }
            }

        private:
            struct ExternalPool
            {
                const GameObjectManager* _pManager{ nullptr };
                uint64                   _key{ 0 };
                ObjectPoolUsage          _usage{};
            };

            mutable mutex                  _mutex{};
            vector<ExternalPool> _listPool SW_GUARDED_BY( _mutex ){};
            uint64 _lastKey                SW_GUARDED_BY( _mutex ){ 0 };
        };

        ExternalObjectPoolRecorder s_externalObjectPoolRecorder{};
#if defined( SW_DO_CHECKS )
        const EngineDevRegistration<&EngineDevTable::_objectPool>::AutoRegister s_externalObjectPoolRecorderAutoRegister{ &s_externalObjectPoolRecorder };
#endif
    } // namespace

    void ExternalObjectPoolRegistry::appendPoolUsage( const GameObjectManager& manager, vector<ObjectPoolUsage>& inoutListUsage )
    {
        s_externalObjectPoolRecorder.appendPoolUsage( manager, inoutListUsage );
    }
} // namespace sw
