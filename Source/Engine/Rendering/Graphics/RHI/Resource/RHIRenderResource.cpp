#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineThreadAccess.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 레지스트리입니다. 소유하지 않습니다. 통보할 대상의 주소만 압니다.
         * @details 첫 사용 시점에 정적 저장소에 한 번 세우고 소멸자를 부르지 않습니다. 함수 지역 static 객체로 두면, 처음 쓴 시점이
         *          엔진 하네스보다 늦을 때(퍼저의 정적 엔진 하네스가 기동한 뒤 첫 머티리얼) `exit()` 의 정적 소멸이 목록을 먼저 지우고,
         *          뒤이어 도는 엔진 정리나 늦게 소멸하는 리소스가 지워진 목록을 씁니다. 버킷 메모리는 마지막 리소스가 소멸할 때
         *          (`~RHIRenderResource` 가 빈 표를 대입) 돌아갑니다.
         * @note 리눅스는 공유 라이브러리와 실행 파일의 정적 소멸이 한 목록에서 섞여 돌아 이 순서가 드러나고, Windows 는 DLL 마다 따로 돌아 드러나지 않습니다.
         */
        struct RenderResourceRegistry
        {
            /** @brief 잠금 밖에서 통보받는 리소스 하나와 그것을 통보하는 스레드입니다. */
            struct NotifiedEntry
            {
                RHIRenderResource* _pResource;
                thread::id         _thread;
            };

            /** @brief 목록을 지킵니다. 목록과 같은 까닭으로 소멸자를 부르지 않습니다. */
            mutex                             _mutex;
            unordered_set<RHIRenderResource*> _uniqueSetResource;
            /// @brief 지금 잠금 밖에서 통보받는 리소스들입니다(`notifyOne`, 준비는 여러 워커가 함께 돈다). 다른 스레드가 그 리소스를 파괴하면 소멸자가 단언한다.
            vector<NotifiedEntry> _listNotified;
        };

        struct RHIRenderResourceInternal
        {
            /**
             * @brief 레지스트리 하나(잠금과 목록을 한 객체로)를 돌려줍니다.
             * @details 서비스 범위의 서브시스템이 소유하지 않는 까닭: 소유자는 리소스 객체들 자신이다. 리소스는 생성자에서 오르고 소멸자에서 빠지며, 엔진을 다시 세워도
             *          정적 객체로 살아남는 리소스(기본 에셋)와 엔진 정리 뒤에 늦게 소멸하는 리소스가 있어, 이 표는 어느 범위보다 오래 살아야 한다(범위가 먼저 사라지면 살아남은 리소스가
             *          장치 해제 통보를 영영 받지 못한다). 그래서 잠금과 목록을 한 객체로 모아 함수가 둘이던 숨은 상태를 하나로 줄이고, 그 객체를 소멸하지 않는 저장소에 둔다.
             */
            static RenderResourceRegistry& getRegistry()
            {
                alignas( RenderResourceRegistry ) static uint8 s_arrStorage[sizeof( RenderResourceRegistry )];
                static RenderResourceRegistry&                 s_registry = *sw_placement_new( s_arrStorage ) RenderResourceRegistry();
                return s_registry;
            }

            /** @brief 지금 등록된 리소스 주소의 사본을 뜹니다. 사본의 주소는 `notifyOne` 로만 부릅니다. */
            static vector<RHIRenderResource*> copyResources()
            {
                scoped_lock<mutex> lock{ getRegistry()._mutex };
                return vector<RHIRenderResource*>( getRegistry()._uniqueSetResource.begin(), getRegistry()._uniqueSetResource.end() );
            }

            /**
             * @brief 사본에서 꺼낸 리소스 하나에 통보를 보냅니다. 리소스의 코드를 부르는 길은 이것 하나이고, 잠금을 쥔 채 부르지 않습니다.
             * @details 사본을 떠서 도는 것만으로는 부족합니다. 머티리얼이 자기 GPU 자원을 놓으면서 빌려 온 텍스처를
             *          돌려주고, 그 참조가 마지막이면 `Texture2D` 가 그 자리에서 파괴됩니다. 사본에 남은 주소는
             *          그 순간 댕글링입니다. 그래서 부르기 직전에 "아직 레지스트리에 있나" 를 잠금 아래에서 다시 묻습니다.
             *          파괴자가 레지스트리에서 자기를 지우므로(같은 잠금), 이 질문은 정확합니다.
             *          잠금을 쥔 채 통보하면 통보가 리소스를 만들거나 놓을 때(같은 잠금), 또 병렬 실행의 합류 대기가 그런 남의 태스크를 대신 돌 때 교착한다.
             */
            template <typename FnNotify>
            static void notifyOne( RHIRenderResource* pResource, FnNotify& notify )
            {
                if ( pResource == nullptr )
                    return;
                const thread::id thisThread = ThreadUtil::getCurrentThreadID();
                {
                    scoped_lock<mutex> lock{ getRegistry()._mutex };
                    // 앞선 통보를 처리하다 사라졌다. 사본에 남은 주소는 이미 남의 것이거나 없는 것이다.
                    if ( getRegistry()._uniqueSetResource.count( pResource ) == 0 )
                        return;
                    getRegistry()._listNotified.push_back( RenderResourceRegistry::NotifiedEntry{ pResource, thisThread } );
                }
                // 통보 중의 리소스를 다른 스레드가 파괴하는 것은 막지 못한다. 통보하는 쪽(백엔드 교체 · 장치 종료)이 에셋 로드 · 해제 워커를 먼저 비워야 한다.
                // 어기면 소멸자가 단언으로 알린다(파생 소멸자가 이미 돌아 기다려도 늦다).
                notify( pResource );
                scoped_lock<mutex>                             lock{ getRegistry()._mutex };
                vector<RenderResourceRegistry::NotifiedEntry>& listNotified  = getRegistry()._listNotified;
                const optional<size_t>                         notifiedIndex = VectorUtil::findIndexIf( listNotified, [&]( const RenderResourceRegistry::NotifiedEntry& entry )
                { return entry._pResource == pResource && entry._thread == thisThread; } );
                if ( notifiedIndex.has_value() )
                    VectorUtil::removeAtSwap( listNotified, *notifiedIndex );
            }

            /** @brief 레지스트리 전체에 통보를 차례로 밀어 넣습니다. 통보 도중 목록이 바뀌어도 안전합니다(`notifyOne`). */
            template <typename FnNotify>
            static void broadcast( FnNotify&& notify )
            {
                for ( RHIRenderResource* pResource : copyResources() )
                {
                    notifyOne( pResource, notify );
                }
            }
        };
    } // namespace

    RHIRenderResource::RHIRenderResource()
    {
        scoped_lock<mutex> lock{ RHIRenderResourceInternal::getRegistry()._mutex };
        RHIRenderResourceInternal::getRegistry()._uniqueSetResource.insert( this );
    }

    RHIRenderResource::~RHIRenderResource()
    {
        scoped_lock<mutex> lock{ RHIRenderResourceInternal::getRegistry()._mutex };
        const thread::id   thisThread              = ThreadUtil::getCurrentThreadID();
        bool               bDestroyedWhileNotified = false;
        for ( const RenderResourceRegistry::NotifiedEntry& entry : RHIRenderResourceInternal::getRegistry()._listNotified )
        {
            bDestroyedWhileNotified = bDestroyedWhileNotified || ( entry._pResource == this && entry._thread != thisThread );
        }
        SW_LOG_ASSERT( bDestroyedWhileNotified == false,
                       "A render resource was destroyed on another thread while the device notified it (release · init) - drain asset loading before swapping or shutting down the device" );
        unordered_set<RHIRenderResource*>& uniqueRegistry = RHIRenderResourceInternal::getRegistry()._uniqueSetResource;
        uniqueRegistry.erase( this );
        // 마지막 리소스가 사라지면 버킷도 놓는다 — 기동 뒤 자란 표가 종료 누수 보고에 남지 않는다. 엔진 기본 에셋이 사는 동안은 비지 않으므로 실행 중에는 일어나지 않는다.
        if ( uniqueRegistry.empty() )
            uniqueRegistry = unordered_set<RHIRenderResource*>{};
    }

    bool RHIRenderResource::initRHI( IRHIDevice* )
    {
        // 기본은 아무것도 하지 않는다. 그릴 때 알아서 다시 초기화되는 리소스는 여기서 할 일이 없다.
        return true;
    }

    uint32 RHIRenderResource::getRegisteredCount()
    {
        scoped_lock<mutex> lock{ RHIRenderResourceInternal::getRegistry()._mutex };
        return static_cast<uint32>( RHIRenderResourceInternal::getRegistry()._uniqueSetResource.size() );
    }

    void RHIRenderResource::releaseAllForDevice( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return;
        RHIRenderResourceInternal::broadcast( [pDevice]( RHIRenderResource* pResource )
        {
            pResource->releaseRHI( pDevice );
        } );
    }

    void RHIRenderResource::clearAllForDevice( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return;
        RHIRenderResourceInternal::broadcast( [pDevice]( RHIRenderResource* pResource )
        {
            pResource->clearRHI( pDevice );
        } );
    }

    uint32 RHIRenderResource::initAllForDevice( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return 0;
        // 1) 디바이스 없는 준비(텍스처 파일 읽기 · 해석)를 워커에 나눈다. 통보 안에서 텍스처마다 디스크를 읽으면 백엔드 교체가 텍스처 수만큼 직렬이 된다.
        //    잠금은 사본을 뜰 때만 쥔다. 병렬 실행의 합류 대기는 남의 태스크(리소스를 만들거나 놓는 로드 완료)를 대신 돌므로, 잠금을 쥔 채 기다리면 같은 잠금에서 교착한다.
        {
            const vector<RHIRenderResource*> listResource = RHIRenderResourceInternal::copyResources();
            struct PrepareJob
            {
                RHIRenderResource* const* _pResource{ nullptr };
                void                      runRange( uint32 start, uint32 end ) const
                {
                    const auto prepare = []( RHIRenderResource* pResource )
                    { pResource->prepareRHI(); };
                    for ( uint32 index = start; index < end; ++index )
                    {
                        RHIRenderResourceInternal::notifyOne( _pResource[index], prepare );
                    }
                }
            };
            PrepareJob job{ listResource.data() };
            EngineThreadAccess::parallelFor( static_cast<uint32>( listResource.size() ), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &PrepareJob::runRange, &job ) );
        }
        // 2) GPU 생성은 디바이스를 쓰는 이 스레드에서 차례로 한다. 어느 리소스인지는 리소스가 자기 로그로 남기고, 여기서는 실패 수를 세어 부른 쪽이 교체를 멈추게 한다.
        uint32 failedCount = 0;
        RHIRenderResourceInternal::broadcast( [pDevice, &failedCount]( RHIRenderResource* pResource )
        {
            if ( pResource->initRHI( pDevice ) == false )
                ++failedCount;
        } );
        return failedCount;
    }
} // namespace sw
