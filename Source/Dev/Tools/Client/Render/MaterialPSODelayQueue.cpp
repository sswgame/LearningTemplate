/**
 * @file MaterialPSODelayQueue.cpp
 * @brief `-gv_psoVariantDelayFrames=<N>` 의 변형 PSO 생성 지연입니다(`IMaterialPSODelayQueue`). 기본 변형이 아닌 변형의 요청을 N 프레임 붙잡아 둔다.
 * @details 결정적 실행은 PSO 를 그 프레임에 다 만들어 `Building` 이 보이지 않는다. 늦추면 그동안 기본 변형으로 대신 그리고(`Render.PSOBaseFallbackBatches`), 준비된 뒤 그림이 같아야 한다.
 *          지연 프레임 수는 렌더 스레드가 변수를 읽지 않도록 게시된 진단 정책 사본(`RenderDiagnostics::get`)에서 읽는다. 배포 구성은 이 소스를 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Renderer/Frame/Resource/IMaterialPSODelayQueue.h"

namespace sw
{
    namespace
    {
        /** @class MaterialPSODelayQueue @brief 관리자 하나가 드는 붙잡은 요청 표입니다. 렌더 스레드에서만 쓴다. */
        class MaterialPSODelayQueue final : public IMaterialPSODelayQueue
        {
        public:
            static unique_ptr<IMaterialPSODelayQueue> create() { return make_unique<MaterialPSODelayQueue>(); }

            [[nodiscard]] bool tryHold( const MaterialPSOKey& key, RHIPipelineStateDesc& inoutDesc, Priority priority, uint64 frameNumber ) override
            {
                const uint32 delayFrames = RenderDiagnostics::get()._psoVariantDelayFrames;
                if ( delayFrames == 0 )
                    return false;
                (void)VectorUtil::removeIf( _listHeld, [&key]( const IMaterialPSODelayQueue::HeldRequest& held )
                { return held._key == key; } );
                _listHeld.push_back( IMaterialPSODelayQueue::HeldRequest{ key, std::move( inoutDesc ), frameNumber + delayFrames, priority } );
                return true;
            }

            [[nodiscard]] bool tryTake( const MaterialPSOKey& key, IMaterialPSODelayQueue::HeldRequest& outRequest ) override
            {
                for ( size_t index = 0; index < _listHeld.size(); ++index )
                {
                    if ( ( _listHeld[index]._key == key ) == false )
                        continue;
                    outRequest = std::move( _listHeld[index] );
                    VectorUtil::removeAt( _listHeld, index );
                    return true;
                }
                return false;
            }

            void takeDue( uint64 frameNumber, vector<IMaterialPSODelayQueue::HeldRequest>& outListRequest ) override
            {
                for ( IMaterialPSODelayQueue::HeldRequest& held : _listHeld )
                {
                    if ( held._releaseFrame <= frameNumber )
                        outListRequest.push_back( std::move( held ) );
                }
                (void)VectorUtil::removeIf( _listHeld, [frameNumber]( const IMaterialPSODelayQueue::HeldRequest& held )
                { return held._releaseFrame <= frameNumber; } );
            }

        private:
            vector<IMaterialPSODelayQueue::HeldRequest> _listHeld;
        };

        const IMaterialPSODelayQueue::AutoRegister s_materialPSODelayAutoRegister{ &MaterialPSODelayQueue::create };
    } // namespace
} // namespace sw
