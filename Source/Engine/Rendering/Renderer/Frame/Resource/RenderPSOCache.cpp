#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/pair.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"

namespace sw
{
    /// 저장소 표 · 잠금 · 레이아웃 캐시 · 변형 빌더와, 공개 함수 둘 이상이 함께 쓰는 도움 함수만 둔다. 공개 함수의 몸통은 바깥 클래스에 한 번 적는다.
    struct RenderPSOCache::Impl
    {
        ShaderBindingLayoutCache                                                        _bindingLayoutCache;
        unordered_map<RHIPipelineStateHandle, const ShaderBindingLayout*> _mapPSOLayout SW_GUARDED_BY( _layoutMutex );
        unordered_map<RHIPipelineStateHandle, RHIPipelineStateDesc> _mapPSODesc         SW_GUARDED_BY( _layoutMutex );
        mutable spin_lock                                                               _layoutMutex;      ///< 기록 워커들이 배치마다 조회만 한다 — 공유 잠금(언리얼 PSO 캐시의 `FRWLock`)
        mutable spin_lock                                                               _materialPSOMutex; ///< `_layoutMutex` 와 같은 까닭의 공유 잠금
        /// @brief 엔진이 만들어 둔 패스별 PSO 입니다(키 = 패스 종류 이름).
        unordered_map<hashed_string, PassPSOEntry> _mapEnginePSO;
        /// @brief 주 출력에 그리는 패스의 PSO 를 대상 렌더 타깃 포맷별로 둡니다(키 = makeOutputPSOKey). 백버퍼와 에디터 뷰 RT 는 포맷이 다를 수 있습니다.
        unordered_map<uint64, RHIPipelineState> _mapOutputPSO;
        /// @brief 코드가 짓는 PSO 입니다(키 = 서술체 지문 `RHIPipelineStateDesc::computeHash`).
        unordered_map<uint64, RHIPipelineState> _mapGlobalPSO;
        /** @brief 만드는 중인 코드 PSO 하나입니다. 빌더를 비운 뒤 다시 넣을 값을 든다(`discardBuilds`). */
        struct PendingGlobalPSO
        {
            RHIPipelineStateDesc _desc{};
            IRHIDevice*          _pDevice{ nullptr };
            const utf8*          _pPurpose{ nullptr };
            TaskExecutionThread  _placement{ TaskExecutionThread::Worker };
        };
        /// @brief 만드는 중인 코드 PSO 입니다(키 = 서술체 지문, 렌더 스레드만 쓴다). 결과를 합치면 지운다.
        unordered_map<uint64, PendingGlobalPSO> _mapPendingGlobalPSO;
        /// @brief 렌더 파이프라인 그래픽스 패스의 PSO 입니다(키 = 패스 이름). 머티리얼 변형의 패스 PSO 이기도 하다.
        unordered_map<hashed_string, RHIPipelineState> _mapPipelinePassPSO;
        /// @brief 렌더 파이프라인 컴퓨트 패스의 PSO 입니다(키 = 패스 이름).
        unordered_map<hashed_string, PassPSOEntry> _mapPipelineComputePSO;
        /// @brief 셰이더 핫 리로드가 위 다섯 표에서 빼 맡아 둔 옛 PSO 입니다(키는 그 표와 같다, `invalidatePSOsUsingShader`). 그 칸에 새 PSO 가 들어오면 놓고(`replacePSO`),
        ///        새 PSO 를 만들지 못하면 되돌린다(`restorePrevious`). 다시 만들지 않는 칸 · 되돌리지 않은 것은 그 칸에 새 PSO 가 오거나 `releaseAll` 까지 남는다. 렌더 스레드만 쓴다(셋업).
        unordered_map<hashed_string, PassPSOEntry>                      _mapPreviousEnginePSO;
        unordered_map<uint64, RHIPipelineState>                         _mapPreviousOutputPSO;
        unordered_map<uint64, RHIPipelineState>                         _mapPreviousGlobalPSO;
        unordered_map<hashed_string, RHIPipelineState>                  _mapPreviousPipelinePassPSO;
        unordered_map<hashed_string, PassPSOEntry>                      _mapPreviousPipelineComputePSO;
        unordered_map<MaterialPSOKey, MaterialPSOEntry> _mapMaterialPSO SW_GUARDED_BY( _materialPSOMutex );
        /// @brief 셰이더 핫 리로드가 변형 표에서 빼 맡아 둔 `Ready` 변형입니다. 같은 키의 새 변형이 오면 놓거나 되돌리고(`setMaterialPSO`), 리로드가 그 패스 PSO 를 새로 만들면 키를 새 핸들로 옮긴다(`moveVariantsToPass`).
        unordered_map<MaterialPSOKey, MaterialPSOEntry> _mapPreviousMaterialPSO SW_GUARDED_BY( _materialPSOMutex );
        /// @brief 머티리얼 변형의 생성 줄과 전용 스레드입니다. 캐시가 소유해 미리보기 렌더러와 함께 씁니다(해제는 `releaseAll` 이 스레드부터 합류합니다).
        MaterialPSOBuilder _materialPSOBuilder{ _bindingLayoutCache };
        uint64             _pollFrameNumber{ ~uint64{ 0 } }; ///< `_buildBudget` 을 연 장치 프레임(렌더 스레드)
        FrameTimeBudget    _buildBudget{};                   ///< 그 프레임의 생성 예산과 쓴 시간(결정적 실행이면 무제한)
        /// @brief 빌더의 완료 목록과 맞바꾸는 그릇입니다(렌더 스레드). 저장소를 오가며 재사용해 결과가 있는 프레임마다 목록을 새로 잡지 않는다.
        vector<MaterialPSOBuilder::Result> _listResultScratch;
        /// @brief 머티리얼 변형 표나 레이아웃 표가 바뀔 때마다 오른다. 배치 PSO 표가 이 값이 같으면 조회를 되풀이하지 않는다(`getGeneration`).
        atomic<uint64> _generation{ 0 };
        /// @brief 되돌림 알림의 구독입니다(`subscribeKeptPrevious`). 개발 도구가 걸고 렌더 스레드가 방송한다 — 걸기 · 놓기 · 방송이 스레드를 가리지 않는다.
        SW_DEV_MEMBER( MulticastDelegate<build::PresentInDev<void( const RHIPipelineStateDesc&, string_view )>, mutex> )
        _onKeptPrevious{};
        void markChanged() { _generation.fetch_add( 1, std::memory_order_relaxed ); }

        /** @brief (패스 종류 이름의 intern 번호 << 32 | 대상 포맷) 키입니다. 프로세스 안의 키라 저장하지 않는다. */
        static uint64 makeOutputPSOKey( const hashed_string& passType, RHIFormat targetFormat )
        {
            return ( static_cast<uint64>( passType.getIndex() ) << 32 ) | static_cast<uint64>( targetFormat );
        }

        static RHIPipelineState&       getPSO( RHIPipelineState& pso ) { return pso; }
        static RHIPipelineState&       getPSO( PassPSOEntry& entry ) { return entry._pso; }
        static const RHIPipelineState& getPSO( const RHIPipelineState& pso ) { return pso; }
        static const RHIPipelineState& getPSO( RHIPipelineState&& pso ) = delete; // 임시 값을 받으면 돌려준 참조가 매달린다
        static const RHIPipelineState& getPSO( const PassPSOEntry& entry ) { return entry._pso; }

        /** @brief 그 키의 항목입니다. 없으면 nullptr 입니다. */
        template <typename TMap, typename TKey>
        static const typename TMap::mapped_type* findEntry( const TMap& map, const TKey& key )
        {
            const auto it = map.find( key );
            return it != map.end() ? &it->second : nullptr;
        }

        /** @brief 그 키의 핸들을 돌려줍니다. 항목이 있으면(값이 0 이어도) true 입니다. */
        template <typename TMap, typename TKey>
        static bool tryGetHandle( const TMap& map, const TKey& key, RHIPipelineStateHandle& outPipelineState )
        {
            const typename TMap::mapped_type* pEntry = findEntry( map, key );
            if ( pEntry == nullptr )
                return false;
            outPipelineState = getPSO( *pEntry )._handle;
            return true;
        }

        /** @brief @p pso 를 놓고 그 핸들을 @p inoutListReleased 에 적는다(레이아웃 · desc 를 지울 목록). 빈 PSO 는 건너뛴다. */
        static void releasePSO( IRHIDevice* pDevice, RHIPipelineState& pso, vector<RHIPipelineStateHandle>& inoutListReleased )
        {
            if ( pso.isValid() == false )
                return;
            inoutListReleased.push_back( pso._handle );
            pso.release( pDevice ); // 장치가 기록 밖으로, 백엔드 해제 큐가 그 PSO 를 쓴 프레임의 GPU 완료 뒤로 미룬다
        }

        /** @brief 표의 PSO 를 모두 놓고 비운다. */
        template <typename TMap>
        static void releaseMap( IRHIDevice* pDevice, TMap& map )
        {
            for ( auto& [key, entry] : map )
            {
                getPSO( entry ).release( pDevice );
            }
            map.clear();
        }

        /** @brief 패스 · 출력 · 코드 · 컴퓨트 PSO 표와 핫 리로드가 맡아 둔 표를 모두 놓고 비운다. 변형은 부르는 쪽이 먼저 놓는다. @p pDevice 가 없으면 핸들만 잊는다. */
        void releasePassMaps( IRHIDevice* pDevice )
        {
            releaseMap( pDevice, _mapEnginePSO );
            releaseMap( pDevice, _mapPreviousEnginePSO );
            releaseMap( pDevice, _mapPipelinePassPSO );
            releaseMap( pDevice, _mapPreviousPipelinePassPSO );
            releaseMap( pDevice, _mapOutputPSO );
            releaseMap( pDevice, _mapPreviousOutputPSO );
            releaseMap( pDevice, _mapGlobalPSO );
            releaseMap( pDevice, _mapPreviousGlobalPSO );
            _mapPendingGlobalPSO.clear();
            releaseMap( pDevice, _mapPipelineComputePSO );
            releaseMap( pDevice, _mapPreviousPipelineComputePSO );
        }

        /** @brief 변형 표 @p map 을 비우고 소유한 PSO 는 놓는다(놓은 핸들은 @p inoutListReleased 에). */
        static void releaseVariants( IRHIDevice* pDevice, unordered_map<MaterialPSOKey, MaterialPSOEntry>& map, vector<RHIPipelineStateHandle>& inoutListReleased )
        {
            for ( auto& [key, entry] : map )
            {
                releasePSO( pDevice, entry._owned, inoutListReleased );
            }
            map.clear();
        }

        /** @brief 패스 PSO @p passPSO 위의 변형을 @p map 에서 지우고 소유한 PSO 는 놓는다. */
        static void releasePassVariants( IRHIDevice* pDevice, unordered_map<MaterialPSOKey, MaterialPSOEntry>& map, RHIPipelineStateHandle passPSO,
                                         vector<RHIPipelineStateHandle>& inoutListReleased )
        {
            for ( auto it = map.begin(); it != map.end(); )
            {
                const bool bOnPass = it->first._passPSO == passPSO || it->second._pso == passPSO;
                if ( bOnPass == false )
                {
                    ++it;
                    continue;
                }
                releasePSO( pDevice, it->second._owned, inoutListReleased );
                it = map.erase( it );
            }
        }

        /**
         * @brief 맡아 둔 변형 표 @p previous 에서 패스 PSO @p oldPassPSO 위의 변형을 @p newPassPSO 위의 키로 옮긴다.
         * @details 변형 키에 패스 PSO 핸들이 들어 있다 — 패스 PSO 가 새로 선 뒤에 변형 생성이 지면 새 키로 되돌리기를 묻는다. 옮기지 않으면 되돌릴 것을 못 찾아 그 배치가 사라진다.
         *          패스 PSO 를 그대로 가리키던(소유하지 않은) 변형은 그 PSO 가 놓이므로 지운다.
         */
        static void moveVariantsToPass( unordered_map<MaterialPSOKey, MaterialPSOEntry>& previous, RHIPipelineStateHandle oldPassPSO, RHIPipelineStateHandle newPassPSO )
        {
            vector<pair<MaterialPSOKey, MaterialPSOEntry>> listMoved; // 훑는 동안 같은 표에 넣지 않는다
            for ( auto it = previous.begin(); it != previous.end(); )
            {
                if ( it->first._passPSO != oldPassPSO )
                {
                    ++it;
                    continue;
                }
                if ( it->second._owned.isValid() )
                {
                    MaterialPSOKey key = it->first;
                    key._passPSO       = newPassPSO;
                    listMoved.emplace_back( key, std::move( it->second ) );
                }
                it = previous.erase( it );
            }
            for ( auto& [key, entry] : listMoved )
            {
                [[maybe_unused]] const bool bInserted = previous.try_emplace( key, std::move( entry ) ).second;
                SW_ASSERT( bInserted ); // 방금 만든 패스 PSO 의 핸들이라 그 위에 맡아 둔 변형이 없다
            }
        }

        /**
         * @brief @p listAffected 의 핸들을 가진 항목을 @p live 에서 빼 @p previous 에 맡긴다. 유효한 PSO 가 칸에 들어올 때 맡아 둔 것을 치우므로(`replacePSO` · `restorePrevious`) 그 자리는 늘 비어 있다.
         * @param bRemoveInvalid 실패(0)로 적힌 항목은 지운다 — 고친 셰이더로 다시 만들어 본다(모듈 프로그램 · 파이프라인 컴퓨트).
         * @param inoutListMoved 맡은 핸들을 덧붙인다(그 위의 머티리얼 변형을 고르고 뺀 수를 센다).
         */
        template <typename TMap>
        static void moveAffectedToPrevious( TMap& live, TMap& previous, const vector<RHIPipelineStateHandle>& listAffected, bool bRemoveInvalid, vector<RHIPipelineStateHandle>& inoutListMoved )
        {
            for ( auto it = live.begin(); it != live.end(); )
            {
                RHIPipelineState& pso       = getPSO( it->second );
                const bool        bInvalid  = bRemoveInvalid && pso.isValid() == false;
                const bool        bAffected = VectorUtil::contains( listAffected, pso._handle );
                if ( bInvalid == false && bAffected == false )
                {
                    ++it;
                    continue;
                }
                if ( bAffected )
                {
                    inoutListMoved.push_back( pso._handle );
                    typename TMap::mapped_type& slot = previous[it->first];
                    SW_ASSERT( getPSO( slot ).isValid() == false );
                    slot = std::move( it->second );
                }
                it = live.erase( it );
            }
        }

        /**
         * @brief 맡아 둔 @p previous 로 되돌려도 되는지다. 만들지 못한 새 셰이더의 레이아웃 @p pNewLayout 과 머티리얼 데이터의 구조가 다르면 알리고 false 다.
         * @details 머티리얼은 새 셰이더의 구조로 이미 다시 쌌다(`Material::ensureShaderLayout`) — 옛 PSO 가 그 버퍼를 읽으면 틀린 값으로 그린다.
         *          @p pNewLayout 이 없거나 비었으면(셰이더 컴파일 · 리플렉션이 졌다) 견줄 것이 없어 되돌린다. `_layoutMutex` 를 잡으므로 변형 잠금 밖에서 부른다.
         */
        bool canRestore( RHIPipelineStateHandle previous, const ShaderBindingLayout* pNewLayout ) const
        {
            if ( pNewLayout == nullptr || pNewLayout->isEmpty() )
                return true;
            const ShaderBindingLayout* pPreviousLayout{ nullptr };
            {
                shared_lock<spin_lock>            lock{ _layoutMutex };
                const ShaderBindingLayout* const* ppLayout = findEntry( _mapPSOLayout, previous );
                if ( ppLayout != nullptr )
                    pPreviousLayout = *ppLayout;
            }
            if ( pPreviousLayout == nullptr || pPreviousLayout->canReadMaterialDataPackedFor( *pNewLayout ) )
                return true;
            SW_LOG_ERROR_ID( "RenderPSOCache.PreviousPSOLayoutChanged", "셰이더 리로드가 머티리얼 데이터의 구조를 바꿨다 - 앞서 만든 PSO 는 새 구조의 버퍼를 읽지 못해 되돌리지 않는다(아래 PSO 오류 참고)" );
            return false;
        }

        /** @brief @p previous 가 그 키에 맡아 둔 PSO 를 @p live 의 그 칸에 되돌리고 핸들을 돌려준다. 맡아 둔 것이 없거나 되돌리면 안 되면(`canRestore`) 0 이다. */
        template <typename TMap, typename TKey>
        RHIPipelineStateHandle restorePrevious( TMap& live, TMap& previous, const TKey& key, const ShaderBindingLayout* pNewLayout ) const
        {
            const auto itPrevious = previous.find( key );
            if ( itPrevious == previous.end() )
                return RHIPipelineStateHandle{ 0 };
            const RHIPipelineStateHandle handle = getPSO( itPrevious->second )._handle;
            if ( canRestore( handle, pNewLayout ) == false )
                return RHIPipelineStateHandle{ 0 };
            typename TMap::mapped_type& slot = live[key];
            SW_ASSERT( getPSO( slot ).isValid() == false ); // 새 PSO 를 만들지 못한 칸만 되돌린다(실패 0 으로 적힌 칸은 덮는다)
            slot = std::move( itPrevious->second );
            previous.erase( itPrevious );
            return handle;
        }

        /**
         * @brief 칸의 옛 PSO 를 놓고(`releaseReplacedPSO`) 새 PSO 를 넣는다. 새 PSO 가 유효하면 핫 리로드가 그 키에 맡아 둔 것도 놓고, 그 위에 맡아 둔 변형은 새 PSO 위로 옮긴다.
         * @details 새 PSO 가 비었으면(실패 기록) 맡아 둔 것은 남긴다 — 부른 쪽이 `restorePrevious` 로 되돌린다.
         */
        template <typename TMap, typename TKey>
        typename TMap::mapped_type& replacePSO( IRHIDevice* pDevice, TMap& live, TMap& previous, const TKey& key, RHIPipelineState&& pso )
        {
            typename TMap::mapped_type& slot = live[key];
            releaseReplacedPSO( pDevice, getPSO( slot ), RHIPipelineStateHandle{ 0 } );
            const auto itPrevious = previous.find( key );
            if ( pso.isValid() && itPrevious != previous.end() )
            {
                releaseReplacedPSO( pDevice, getPSO( itPrevious->second ), pso._handle );
                previous.erase( itPrevious );
            }
            getPSO( slot ) = std::move( pso );
            return slot;
        }

        /**
         * @brief 칸에서 나가는 PSO @p replaced 를 놓고, 그것을 패스 PSO 로 삼던 변형과 놓은 핸들의 레이아웃 · desc 를 지운다.
         * @param reloadedPSO 핫 리로드가 맡아 둔 PSO 를 대신할 새 PSO 다. 있으면 그 위에 맡아 둔 변형은 놓지 않고 새 PSO 위로 옮긴다. 리로드가 아닌 덮어쓰기는 0 이고 맡아 둔 변형도 놓는다.
         */
        void releaseReplacedPSO( IRHIDevice* pDevice, RHIPipelineState& replaced, RHIPipelineStateHandle reloadedPSO )
        {
            if ( replaced.isValid() == false )
                return;
            const RHIPipelineStateHandle   passPSO = replaced._handle;
            vector<RHIPipelineStateHandle> listReleased;
            releasePSO( pDevice, replaced, listReleased );
            {
                scoped_lock<spin_lock> lock{ _materialPSOMutex };
                markChanged();
                // 변형 키에 패스 PSO 핸들이 들어 있다 — 옛 핸들 위의 변형은 다시 찾는 쪽이 없어 남기면 쌓이고, 패스 PSO 를 그대로 가리키는(소유하지 않은) 변형은 놓은 핸들을 그린다.
                releasePassVariants( pDevice, _mapMaterialPSO, passPSO, listReleased );
                if ( reloadedPSO != nullptr )
                    moveVariantsToPass( _mapPreviousMaterialPSO, passPSO, reloadedPSO );
                else
                    releasePassVariants( pDevice, _mapPreviousMaterialPSO, passPSO, listReleased );
            }
            removeLayouts( listReleased );
        }

        /** @brief 만드는 중인 코드 PSO 를 빌더의 급한 줄에 넣는다. */
        void submitGlobalPSO( uint64 descHash, const PendingGlobalPSO& pending )
        {
            MaterialPSOBuilder::Job job{};
            job._desc           = pending._desc;
            job._globalDescHash = descHash;
            _materialPSOBuilder.submit( pending._pDevice, std::move( job ), Priority::High, pending._placement );
        }

        /** @brief 빌더에 맡긴 작업을 모두 무효로 하고 만드는 중인 코드 PSO 만 새로 넣는다 — 변형은 다음 셋업이 다시 청하지만 코드 PSO 는 셋업에서 한 번만 청한 것이 있다(디퍼드 타일). */
        void discardBuilds()
        {
            _materialPSOBuilder.discardPending();
            for ( const auto& [descHash, pending] : _mapPendingGlobalPSO )
            {
                submitGlobalPSO( descHash, pending );
            }
        }

        /** @brief 빌더가 끝낸 코드 PSO @p result 를 @p owner(이 저장소)에 합칩니다. 새 PSO 가 섰으면 true 입니다. */
        bool storeGlobalResult( RenderPSOCache& owner, IRHIDevice* pDevice, MaterialPSOBuilder::Result& result )
        {
            const auto        itPending = _mapPendingGlobalPSO.find( result._globalDescHash );
            const utf8* const pPurpose  = itPending != _mapPendingGlobalPSO.end() ? itPending->second._pPurpose : "";
            const bool        bCreated  = result._pso.isValid();
            if ( bCreated )
            {
                SW_ASSERT( result._pLayout != nullptr );
                owner.linkLayout( result._pso._handle, *result._pLayout, std::move( result._desc ) );
                owner.setGlobalPSO( pDevice, result._globalDescHash, std::move( result._pso ) );
            }
            else if ( owner.restoreGlobalPSO( result._globalDescHash, result._pLayout ) != nullptr )
            {
                // 셰이더 핫 리로드가 맡아 둔 같은 서술의 옛 PSO 를 칸에 되돌렸다 — 다음 조회는 만들기를 되풀이하지 않는다.
                SW_LOG_ERROR_ID( "RenderPSOCache.GlobalPSOKeptPrevious", "%# PSO 를 셰이더 리로드 뒤에 '%#' 로 다시 만들지 못했다(위 셰이더 오류 참고) - 앞서 만든 PSO 로 계속 그린다", pPurpose, result._desc._pixelShaderPath );
                owner.notifyKeptPrevious( result._desc, pPurpose );
            }
            else
            {
                SW_LOG_ERROR_ID( "RenderPSOCache.GlobalPSOFailed", "The %# PSO could not be created from '%#' (see the shader error above) - it is not drawn", pPurpose, result._desc._pixelShaderPath );
                owner.setGlobalPSO( pDevice, result._globalDescHash, RHIPipelineState{} ); // 실패도 적는다 — 같은 컴파일을 되풀이하지 않는다
            }
            _mapPendingGlobalPSO.erase( result._globalDescHash );
            return bCreated;
        }

        /** @brief 놓은 핸들의 레이아웃 · desc 를 지운다. */
        void removeLayouts( vector_reference<const RHIPipelineStateHandle> listReleased )
        {
            scoped_lock<spin_lock> lock{ _layoutMutex };
            markChanged();
            for ( const RHIPipelineStateHandle pso : listReleased )
            {
                _mapPSOLayout.erase( pso );
                _mapPSODesc.erase( pso );
            }
        }
    };

    RenderPSOCache::RenderPSOCache()
        : _impl{ make_unique<Impl>() }
    {
    }

    RenderPSOCache::~RenderPSOCache() = default;

    const unordered_map<hashed_string, RenderPSOCache::PassPSOEntry>& RenderPSOCache::getEnginePSOs() const
    {
        return _impl->_mapEnginePSO;
    }

    ShaderBindingLayoutCache& RenderPSOCache::getBindingLayoutCache()
    {
        return _impl->_bindingLayoutCache;
    }

    void RenderPSOCache::linkLayout( RHIPipelineStateHandle pso, const ShaderBindingLayout& layout, RHIPipelineStateDesc desc )
    {
        if ( pso == nullptr )
            return;
        scoped_lock<spin_lock> lock{ _impl->_layoutMutex };
        _impl->markChanged();
        _impl->_mapPSOLayout[pso] = &layout;
        _impl->_mapPSODesc[pso]   = std::move( desc );
    }

    const ShaderBindingLayout* RenderPSOCache::findLayout( RHIPipelineStateHandle pso ) const
    {
        shared_lock<spin_lock>            lock{ _impl->_layoutMutex };
        const ShaderBindingLayout* const* ppLayout = Impl::findEntry( _impl->_mapPSOLayout, pso );
        return ppLayout != nullptr ? *ppLayout : nullptr;
    }

    bool RenderPSOCache::tryGetDesc( RHIPipelineStateHandle pso, RHIPipelineStateDesc& outDesc ) const
    {
        shared_lock<spin_lock>      lock{ _impl->_layoutMutex };
        const RHIPipelineStateDesc* pDesc = Impl::findEntry( _impl->_mapPSODesc, pso );
        if ( pDesc == nullptr )
            return false;
        outDesc = *pDesc;
        return true;
    }

    bool RenderPSOCache::hasSameVertexShader( RHIPipelineStateHandle first, RHIPipelineStateHandle second ) const
    {
        shared_lock<spin_lock>      lock{ _impl->_layoutMutex };
        const RHIPipelineStateDesc* pFirst  = Impl::findEntry( _impl->_mapPSODesc, first );
        const RHIPipelineStateDesc* pSecond = Impl::findEntry( _impl->_mapPSODesc, second );
        return pFirst != nullptr && pSecond != nullptr && pFirst->_vertexShaderPath == pSecond->_vertexShaderPath;
    }

    RHIFormat RenderPSOCache::findDepthStencilFormat( RHIPipelineStateHandle pso ) const
    {
        shared_lock<spin_lock>      lock{ _impl->_layoutMutex };
        const RHIPipelineStateDesc* pDesc = Impl::findEntry( _impl->_mapPSODesc, pso );
        return pDesc != nullptr ? pDesc->_depthStencilFormat : RHIFormat::Unknown;
    }

    void RenderPSOCache::registerDesc( RHIPipelineStateHandle pso, const RHIPipelineStateDesc& desc )
    {
        if ( pso == nullptr )
            return;
        scoped_lock<spin_lock> lock{ _impl->_layoutMutex };
        _impl->_mapPSODesc[pso] = desc;
    }

    void RenderPSOCache::setEnginePSO( IRHIDevice* pDevice, const hashed_string& passType, RHIPipelineState&& pso, const ComputeShaderBindings& computeBindings )
    {
        PassPSOEntry& slot    = _impl->replacePSO( pDevice, _impl->_mapEnginePSO, _impl->_mapPreviousEnginePSO, passType, std::move( pso ) );
        slot._computeBindings = computeBindings;
    }

    RHIPipelineStateHandle RenderPSOCache::restoreEnginePSO( const hashed_string& passType, const ShaderBindingLayout* pNewLayout )
    {
        return _impl->restorePrevious( _impl->_mapEnginePSO, _impl->_mapPreviousEnginePSO, passType, pNewLayout );
    }

    RHIPipelineStateHandle RenderPSOCache::findEnginePSO( const hashed_string& passType ) const
    {
        const PassPSOEntry* pEntry = Impl::findEntry( _impl->_mapEnginePSO, passType );
        return pEntry != nullptr ? pEntry->_pso._handle : RHIPipelineStateHandle{ 0 };
    }

    ComputePipeline RenderPSOCache::findEngineComputePSO( const hashed_string& passType ) const
    {
        const PassPSOEntry* pEntry = Impl::findEntry( _impl->_mapEnginePSO, passType );
        return pEntry != nullptr ? ComputePipeline{ pEntry->_pso._handle, pEntry->_computeBindings } : ComputePipeline{};
    }

    void RenderPSOCache::setOutputPSO( IRHIDevice* pDevice, const hashed_string& passType, RHIFormat targetFormat, RHIPipelineState&& pso )
    {
        (void)_impl->replacePSO( pDevice, _impl->_mapOutputPSO, _impl->_mapPreviousOutputPSO, Impl::makeOutputPSOKey( passType, targetFormat ), std::move( pso ) );
    }

    RHIPipelineStateHandle RenderPSOCache::restoreOutputPSO( const hashed_string& passType, RHIFormat targetFormat, const ShaderBindingLayout* pNewLayout )
    {
        return _impl->restorePrevious( _impl->_mapOutputPSO, _impl->_mapPreviousOutputPSO, Impl::makeOutputPSOKey( passType, targetFormat ), pNewLayout );
    }

    bool RenderPSOCache::tryGetOutputPSO( const hashed_string& passType, RHIFormat targetFormat, RHIPipelineStateHandle& outPipelineState ) const
    {
        return Impl::tryGetHandle( _impl->_mapOutputPSO, Impl::makeOutputPSOKey( passType, targetFormat ), outPipelineState );
    }

    void RenderPSOCache::setGlobalPSO( IRHIDevice* pDevice, uint64 descHash, RHIPipelineState&& pso )
    {
        (void)_impl->replacePSO( pDevice, _impl->_mapGlobalPSO, _impl->_mapPreviousGlobalPSO, descHash, std::move( pso ) );
    }

    RHIPipelineStateHandle RenderPSOCache::restoreGlobalPSO( uint64 descHash, const ShaderBindingLayout* pNewLayout )
    {
        return _impl->restorePrevious( _impl->_mapGlobalPSO, _impl->_mapPreviousGlobalPSO, descHash, pNewLayout );
    }

    RenderPSOCache::PSOLookup RenderPSOCache::findGlobalPSO( uint64 descHash ) const
    {
        RHIPipelineStateHandle pso{ 0 };
        if ( Impl::tryGetHandle( _impl->_mapGlobalPSO, descHash, pso ) )
            return PSOLookup{ pso != nullptr ? AsyncLoadState::Ready : AsyncLoadState::Failed, pso };
        (void)Impl::tryGetHandle( _impl->_mapPreviousGlobalPSO, descHash, pso ); // 맡아 둔 옛 PSO 가 없으면 0 그대로다
        return PSOLookup{ ContainerUtil::contains( _impl->_mapPendingGlobalPSO, descHash ) ? AsyncLoadState::Pending : AsyncLoadState::Idle, pso };
    }

    void RenderPSOCache::requestGlobalPSO( IRHIDevice* pDevice, const RHIPipelineStateDesc& desc, uint64 descHash, const utf8* pPurpose, const TaskExecutionThread placement )
    {
        const auto [itPending, bInserted] = _impl->_mapPendingGlobalPSO.try_emplace( descHash, Impl::PendingGlobalPSO{ desc, pDevice, pPurpose, placement } );
        if ( bInserted )
            _impl->submitGlobalPSO( descHash, itPending->second );
    }

    void RenderPSOCache::setPipelinePassPSO( IRHIDevice* pDevice, const hashed_string& passName, RHIPipelineState&& pso )
    {
        (void)_impl->replacePSO( pDevice, _impl->_mapPipelinePassPSO, _impl->_mapPreviousPipelinePassPSO, passName, std::move( pso ) );
    }

    RHIPipelineStateHandle RenderPSOCache::restorePipelinePassPSO( const hashed_string& passName, const ShaderBindingLayout* pNewLayout )
    {
        return _impl->restorePrevious( _impl->_mapPipelinePassPSO, _impl->_mapPreviousPipelinePassPSO, passName, pNewLayout );
    }

    bool RenderPSOCache::tryGetPipelinePassPSO( const hashed_string& passName, RHIPipelineStateHandle& outPipelineState ) const
    {
        return Impl::tryGetHandle( _impl->_mapPipelinePassPSO, passName, outPipelineState );
    }

    void RenderPSOCache::setPipelineComputePSO( IRHIDevice* pDevice, const hashed_string& passName, RHIPipelineState&& pso, const ComputeShaderBindings& computeBindings )
    {
        PassPSOEntry& slot    = _impl->replacePSO( pDevice, _impl->_mapPipelineComputePSO, _impl->_mapPreviousPipelineComputePSO, passName, std::move( pso ) );
        slot._computeBindings = computeBindings;
    }

    RHIPipelineStateHandle RenderPSOCache::restorePipelineComputePSO( const hashed_string& passName, const ShaderBindingLayout* pNewLayout )
    {
        return _impl->restorePrevious( _impl->_mapPipelineComputePSO, _impl->_mapPreviousPipelineComputePSO, passName, pNewLayout );
    }

    Subscription RenderPSOCache::subscribeKeptPrevious( KeptPreviousDelegate observer )
    {
        return _impl->_onKeptPrevious.add( std::move( observer ) );
    }

    void RenderPSOCache::notifyKeptPrevious( const RHIPipelineStateDesc& desc, string_view label )
    {
        _impl->_onKeptPrevious.broadcast( desc, label );
    }

    bool RenderPSOCache::tryGetPipelineComputePSO( const hashed_string& passName, ComputePipeline& outPipeline ) const
    {
        const PassPSOEntry* pEntry = Impl::findEntry( _impl->_mapPipelineComputePSO, passName );
        if ( pEntry == nullptr )
            return false;
        outPipeline = ComputePipeline{ pEntry->_pso._handle, pEntry->_computeBindings };
        return true;
    }

    bool RenderPSOCache::hasMaterialPSO( const MaterialPSOKey& key ) const
    {
        shared_lock<spin_lock> lock{ _impl->_materialPSOMutex };
        return Impl::findEntry( _impl->_mapMaterialPSO, key ) != nullptr;
    }

    bool RenderPSOCache::beginMaterialPSO( const MaterialPSOKey& key )
    {
        // 프레임마다 모든 배치 조합이 부르고 거의 다 이미 있는 키라 읽기 잠금으로 먼저 본다(배타 잠금은 읽는 쪽을 모두 세운다). 없을 때만 배타로 올리고,
        // 두 잠금 사이에 다른 쪽이 넣었을 수 있어 try_emplace 가 다시 확인한다.
        if ( hasMaterialPSO( key ) )
            return false;
        scoped_lock<spin_lock> lock{ _impl->_materialPSOMutex };
        const bool             bInserted = _impl->_mapMaterialPSO.try_emplace( key, MaterialPSOEntry::makeBuilding() ).second;
        if ( bInserted )
            _impl->markChanged();
        return bInserted;
    }

    uint64 RenderPSOCache::getGeneration() const
    {
        return _impl->_generation.load( std::memory_order_relaxed );
    }

    AsyncLoadState RenderPSOCache::setMaterialPSO( IRHIDevice* pDevice, const MaterialPSOKey& key, MaterialPSOEntry&& entry )
    {
        SW_ASSERT( entry._state != AsyncLoadState::Idle );
        Impl&                          impl = *_impl;
        vector<RHIPipelineStateHandle> listReleased;
        AsyncLoadState                 storedState{ AsyncLoadState::Idle }; // 되돌리면 맡아 둔 항목의 상태가 된다 — 아래 잠금 안에서 정한다
        bool                           bRestore{ false };
        if ( entry._state == AsyncLoadState::Failed )
        {
            // 되돌려도 되는지는 레이아웃 잠금을 잡아 본다 — 변형 잠금과 겹쳐 잡지 않게 먼저 정한다(맡아 둔 표는 렌더 스레드만 바꾼다).
            RHIPipelineStateHandle previousPSO{ 0 };
            {
                shared_lock<spin_lock>  lock{ impl._materialPSOMutex };
                const MaterialPSOEntry* pPrevious = Impl::findEntry( impl._mapPreviousMaterialPSO, key );
                if ( pPrevious != nullptr )
                    previousPSO = pPrevious->_pso;
            }
            bRestore = previousPSO != nullptr && impl.canRestore( previousPSO, entry._pFailedLayout );
        }
        {
            scoped_lock<spin_lock> lock{ impl._materialPSOMutex };
            impl.markChanged();
            // 핫 리로드가 맡아 둔 옛 변형: 새 변형을 만들지 못했으면 되돌리고, 만들었으면 놓는다. 만드는 중이거나 되돌리지 않는 실패면 그대로 맡아 둔다.
            const auto itPrevious   = impl._mapPreviousMaterialPSO.find( key );
            const bool bHasPrevious = itPrevious != impl._mapPreviousMaterialPSO.end();
            const bool bResolved    = bRestore || entry._state == AsyncLoadState::Ready;
            if ( bHasPrevious && bResolved )
            {
                if ( bRestore )
                    entry = std::move( itPrevious->second );
                else
                    Impl::releasePSO( pDevice, itPrevious->second._owned, listReleased );
                impl._mapPreviousMaterialPSO.erase( itPrevious );
            }
            storedState = entry._state;
            // 덮이는 항목이 소유한 PSO 도 놓는다 — 핸들만 잊으면 드라이버 객체가 남는다.
            MaterialPSOEntry& slot = impl._mapMaterialPSO[key];
            Impl::releasePSO( pDevice, slot._owned, listReleased );
            slot = std::move( entry );
        }
        if ( listReleased.empty() == false )
            impl.removeLayouts( listReleased ); // 변형 잠금과 겹쳐 잡지 않는다
        return storedState;
    }

    RenderPSOCache::PSOLookup RenderPSOCache::findMaterialPSO( const MaterialPSOKey& key ) const
    {
        shared_lock<spin_lock>  lock{ _impl->_materialPSOMutex };
        const MaterialPSOEntry* pEntry = Impl::findEntry( _impl->_mapMaterialPSO, key );
        if ( pEntry == nullptr )
            return PSOLookup{};
        return PSOLookup{ pEntry->_state, pEntry->_state == AsyncLoadState::Ready ? pEntry->_pso : RHIPipelineStateHandle{ 0 } };
    }

    void RenderPSOCache::requestMaterialPSO( IRHIDevice* pDevice, const MaterialPSOKey& key, RHIPipelineStateDesc&& desc, const Priority priority, const TaskExecutionThread placement )
    {
        _impl->_materialPSOBuilder.submit( pDevice, MaterialPSOBuilder::Job{ key, std::move( desc ) }, priority, placement );
    }

    uint32 RenderPSOCache::pollMaterialPSOBuilds( IRHIDevice* pDevice, const TaskExecutionThread placement, uint32 budgetMicroseconds )
    {
        if ( pDevice == nullptr )
            return 0;
        Impl& impl = *_impl;
        if ( impl._pollFrameNumber != pDevice->getFrameNumber() )
        {
            impl._pollFrameNumber = pDevice->getFrameNumber();
            impl._buildBudget     = FrameTimeBudget::fromMicroseconds( budgetMicroseconds );
            SW_PROFILE_COUNT( "RT.PSO.pendingBuilds", getPendingMaterialPSOBuilds() ); // 카운터는 프레임 합이라 프레임에 한 번 낸다(앞 프레임까지 밀린 수)
        }
        if ( placement == TaskExecutionThread::CallingThread && impl._buildBudget.isExhausted() == false )
            (void)impl._materialPSOBuilder.createOnCaller( impl._buildBudget );
        vector<MaterialPSOBuilder::Result>& listResult = impl._listResultScratch;
        impl._materialPSOBuilder.takeResults( listResult );
        uint32 readyCount{ 0 };
        for ( MaterialPSOBuilder::Result& result : listResult )
        {
            if ( result._bDiscarded )
            {
                // 핫 리로드 앞에 시작한 생성이다 — 옛 바이트코드일 수 있고 그 키의 항목은 이미 지웠거나 새로 만드는 중이다.
                result._pso.release( pDevice );
                continue;
            }
            if ( result._globalDescHash != 0 )
            {
                readyCount += impl.storeGlobalResult( *this, pDevice, result ) ? 1u : 0u;
                continue;
            }
            if ( result._pso.isValid() == false )
            {
                // 컴파일 실패다. 패스 PSO(다른 셰이더 · 다른 보기 모드)로 그리면 틀린 그림이 통과하므로 이 조합은 그리지 않고 오류를 남긴다.
                // 핫 리로드가 맡아 둔 옛 변형이 있고 머티리얼 구조가 그대로면 그것으로 계속 그린다(마지막으로 만들어진 판이다).
                if ( setMaterialPSO( pDevice, result._key, MaterialPSOEntry::makeFailed( result._pLayout ) ) == AsyncLoadState::Ready )
                {
                    SW_LOG_ERROR_ID( "RenderPSOCache.MaterialPSOVariantKept", "머티리얼 PSO 변형 '%#' 을 셰이더 리로드 뒤에 다시 만들지 못했다 - 이 배치들은 앞서 만든 PSO 로 계속 그린다", result._desc._vertexShaderPath );
                    notifyKeptPrevious( result._desc, "material variant" );
                }
                else
                {
                    SW_LOG_ERROR_ID( "RenderPSOCache.MaterialPSOVariantFailed", "Material PSO variant '%#' failed to build - these batches are not drawn", result._desc._vertexShaderPath );
                }
                continue;
            }
            // 레이아웃은 만든 쪽(빌더 스레드 · `createOnCaller` 의 작업 풀)이 이미 구했다 — 여기서 리플렉션하지 않는다. 서술은 이 뒤에 읽지 않아 옮긴다.
            SW_ASSERT( result._pLayout != nullptr );
            linkLayout( result._pso._handle, *result._pLayout, std::move( result._desc ) );
            (void)setMaterialPSO( pDevice, result._key, MaterialPSOEntry::ready( std::move( result._pso ) ) );
            ++readyCount;
        }
        listResult.clear(); // 용량만 남긴다 — 다음 맞바꾸기에서 빌더가 이 저장소를 쓴다
        return readyCount;
    }

    uint32 RenderPSOCache::getPendingMaterialPSOBuilds() const
    {
        return _impl->_materialPSOBuilder.getPendingCount();
    }

    void RenderPSOCache::releaseAll( IRHIDevice* pDevice )
    {
        // 빌더 스레드가 디바이스를 쓰므로 가장 먼저 합류한다(줄은 버리고, 끝났으나 가져가지 않은 PSO 는 파괴한다).
        _impl->_materialPSOBuilder.shutdown( pDevice );
        releasePSOs( pDevice );
    }

    void RenderPSOCache::releasePSOs( IRHIDevice* pDevice )
    {
        Impl& impl = *_impl;
        if ( pDevice == nullptr )
        {
            clearAll();
            return;
        }
        impl._materialPSOBuilder.discardPending(); // 만드는 중인 것은 기다리지 않는다 — 끝나면 다음 `pollMaterialPSOBuilds` 가 버린다

        // 퍼뮤테이션 변형을 패스 PSO 보다 먼저 놓는다. 패스 PSO 를 그대로 가리키는 항목은 소유한 것이 없어 놓을 것이 없다. 핫 리로드가 맡아 둔 것도 함께 놓는다.
        {
            const ScopedDeferredLog        deferredLog;
            scoped_lock<spin_lock>         lock{ impl._materialPSOMutex };
            vector<RHIPipelineStateHandle> listReleased; // 레이아웃 표를 아래에서 통째로 비워 쓰지 않는다
            impl.markChanged();
            Impl::releaseVariants( pDevice, impl._mapMaterialPSO, listReleased );
            Impl::releaseVariants( pDevice, impl._mapPreviousMaterialPSO, listReleased );
        }
        impl.releasePassMaps( pDevice );

        // 두 맵은 방금 파괴한 PSO 핸들을 키로 가지고 있다. 핸들에 generation 이 들어 있어 같은 핸들이 다시 발급되어도
        // 이전 항목을 집는 일은 없지만, 셰이더 리로드마다 PSO 를 다시 만드는 지금은 그대로 두면
        // 죽은 항목(RHIPipelineStateDesc 통째)이 계속 쌓인다.
        {
            scoped_lock<spin_lock> lock{ impl._layoutMutex };
            impl.markChanged();
            impl._mapPSOLayout.clear();
            impl._mapPSODesc.clear();
        }
    }

    uint32 RenderPSOCache::invalidatePSOsUsingShader( string_view shaderPath )
    {
        Impl& impl = *_impl;
        // 1) 그 셰이더를 쓰는 PSO — desc 의 세 경로를 레이아웃 캐시와 같은 규칙으로 본다(버릴 레이아웃을 쥔 PSO 가 칸에 남지 않게).
        vector<RHIPipelineStateHandle> listAffected;
        {
            scoped_lock<spin_lock> lock{ impl._layoutMutex };
            for ( const auto& [pso, desc] : impl._mapPSODesc )
            {
                if ( ShaderBindingLayoutCache::usesShader( desc, shaderPath ) )
                    listAffected.push_back( pso );
            }
        }
        vector<RHIPipelineStateHandle> listMovedPass;  // 맡은 엔진 · 파이프라인 패스 PSO — 그 위의 변형도 다시 만든다
        vector<RHIPipelineStateHandle> listMovedOther; // 맡은 출력 · 코드 · 컴퓨트 PSO(변형이 없다)

        // 2) 엔진 · 패스 · 출력 · 코드 · 컴퓨트 PSO 를 칸에서 빼 맡아 둔다 — 새 PSO 를 만든 쪽이 그 칸에 넣을 때 놓고, 만들지 못하면 되돌린다.
        //    실패(0)로 적힌 모듈 프로그램 · 파이프라인 컴퓨트는 지워 고친 셰이더로 다시 만들어 보게 한다.
        Impl::moveAffectedToPrevious( impl._mapEnginePSO, impl._mapPreviousEnginePSO, listAffected, false, listMovedPass );
        Impl::moveAffectedToPrevious( impl._mapPipelinePassPSO, impl._mapPreviousPipelinePassPSO, listAffected, false, listMovedPass );
        Impl::moveAffectedToPrevious( impl._mapOutputPSO, impl._mapPreviousOutputPSO, listAffected, false, listMovedOther );
        Impl::moveAffectedToPrevious( impl._mapGlobalPSO, impl._mapPreviousGlobalPSO, listAffected, true, listMovedOther );
        Impl::moveAffectedToPrevious( impl._mapPipelineComputePSO, impl._mapPreviousPipelineComputePSO, listAffected, true, listMovedOther );
        uint32 movedCount = static_cast<uint32>( listMovedPass.size() + listMovedOther.size() );

        // 3) 머티리얼 변형. 제 셰이더가 바뀌었거나 제 패스 PSO 를 뺀 변형만 다시 만든다 — 다 만든 것은 맡아 두고, 실패 · 만드는 중인 것은 지운다.
        {
            scoped_lock<spin_lock> lock{ impl._materialPSOMutex };
            impl.markChanged();
            for ( auto it = impl._mapMaterialPSO.begin(); it != impl._mapMaterialPSO.end(); )
            {
                MaterialPSOEntry& entry      = it->second;
                const bool        bReady     = entry._state == AsyncLoadState::Ready;
                const bool        bPassMoved = VectorUtil::contains( listMovedPass, it->first._passPSO );
                const bool        bOwnShader = VectorUtil::contains( listAffected, entry._pso );
                const bool        bCurrent   = bReady && bPassMoved == false && bOwnShader == false;
                if ( bCurrent )
                {
                    ++it;
                    continue;
                }
                if ( bReady )
                {
                    movedCount += entry._owned.isValid() ? 1u : 0u;
                    MaterialPSOEntry& slot = impl._mapPreviousMaterialPSO[it->first];
                    SW_ASSERT( slot._owned.isValid() == false ); // `Ready` 를 적을 때 맡아 둔 것을 치웠다(`setMaterialPSO`)
                    slot = std::move( entry );
                }
                it = impl._mapMaterialPSO.erase( it );
            }
        }

        // 4) 그 셰이더의 레이아웃 캐시. 맡아 둔 PSO 의 레이아웃 · desc 는 남긴다 — 되돌리면 그대로 쓰고,
        //    레이아웃 캐시는 뺀 항목을 캐시 수명 동안 들고 있다(`ShaderBindingLayoutCache::invalidateByShaderPath`).
        impl._bindingLayoutCache.invalidateByShaderPath( shaderPath );

        // 5) 만드는 중인 것은 모두 무효로 한다 — 옛 바이트코드를 집었을 수 있다. 변형은 다음 셋업이 다시 넣고, 코드 PSO 는 여기서 다시 넣는다(레이아웃 캐시를 비운 뒤라야 새 레이아웃을 집는다).
        impl.discardBuilds();
        return movedCount;
    }

    uint32 RenderPSOCache::releaseMaterialPSOs( IRHIDevice* pDevice )
    {
        Impl& impl = *_impl;
        impl.discardBuilds(); // 만드는 중인 결과가 지운 키로 돌아오지 않게
        vector<RHIPipelineStateHandle> listReleased;
        {
            scoped_lock<spin_lock> lock{ impl._materialPSOMutex };
            impl.markChanged();
            // 패스 PSO 를 그대로 가리키는 항목은 놓을 것이 없다. 핫 리로드가 맡아 둔 변형도 놓는다 — 이 뒤로는 모두 새로 만든다.
            Impl::releaseVariants( pDevice, impl._mapMaterialPSO, listReleased );
            Impl::releaseVariants( pDevice, impl._mapPreviousMaterialPSO, listReleased );
        }
        impl.removeLayouts( listReleased );
        return static_cast<uint32>( listReleased.size() );
    }

    void RenderPSOCache::clearAll()
    {
        Impl& impl = *_impl;
        impl._materialPSOBuilder.shutdown( nullptr );
        impl.releasePassMaps( nullptr ); // 장치가 없다 — 핸들만 잊는다
        {
            scoped_lock<spin_lock> lock{ impl._materialPSOMutex };
            impl.markChanged();
            impl._mapMaterialPSO.clear();
            impl._mapPreviousMaterialPSO.clear();
        }
        {
            scoped_lock<spin_lock> lock{ impl._layoutMutex };
            impl.markChanged();
            impl._mapPSOLayout.clear();
            impl._mapPSODesc.clear();
        }
    }
} // namespace sw
