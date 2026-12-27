/**
 * @file TransientAttachmentPool.h
 * @brief 이름으로 찾는 프레임 첨부(트랜지언트 렌더 타깃) 풀입니다. 파이프라인 XML 이 선언한 첨부를 창 크기로 보관합니다.
 * @details 트랜지언트는 구성이 바뀔 때만 다시 만들어집니다(창 크기, 파이프라인). 프레임 안에서는 이름 → (텍스처, SRV)
 *          조회와 "이 첨부를 이번 프레임에 처음 여는가" 판정만 일어나고, 후자는 같은 레벨의 패스들이 동시에 부릅니다.
 *          언리얼 RDG 는 생명주기가 겹치지 않는 트랜지언트끼리 메모리를 공유하지만 여기는 각 첨부를 프레임 내내 보관합니다.
 *          정확성 문제는 아니고 메모리 차이입니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    class IRHIDevice;
    struct RHITextureDesc;

    class SharedTransientTexturePool;

    /**
     * @class TransientAttachmentPool
     * @brief 첨부 텍스처와 그 bindless SRV 의 소유자입니다. 한 크기로 만들고, 이름으로 찾고, 한 번에 놓습니다.
     */
    class SW_API TransientAttachmentPool
    {
    public:
        /**
         * @brief 첨부 하나입니다(텍스처와 그 bindless SRV).
         * @details 텍스처와 SRV 를 한 맵의 한 원소로 둡니다. 이름 하나로 둘 다 필요한 자리가 패스마다 여러 번 돌고,
         *          맵을 둘로 나누면 해시가 두 번이고 한쪽에만 넣는 실수가 조용히 어긋납니다.
         */
        struct Attachment
        {
            RHITextureHandle        _texture{ 0 };
            RHITextureSRVIndex      _srv{ kInvalidDescriptorIndex };
            RHIUnorderedAccessIndex _uav{ kInvalidDescriptorIndex }; ///< RW 텍스처 번호입니다. 컴퓨트 패스가 쓰는 첨부만 있습니다
            uint32                  _width{ 0 };                     ///< 이 첨부의 실제 크기(풀 크기를 나눗수로 나눈 값, 올림)
            uint32                  _height{ 0 };
            RHIFormat               _format{ RHIFormat::Unknown };                    ///< 만들 때의 포맷(파이프라인 XML 의 선언)
            RHIAttachmentOps        _ops{};                                           ///< 초기값 · 로드 · 저장 동작 — 파이프라인 XML 의 선언
            uint32                  _idleFrames{ 0 };                                 ///< 쓰는 패스가 이어서 돌지 않은 프레임 수(`releaseIfIdle`)
            uint32                  _sharedIndex{ constant::invalid_index::kUint32 }; ///< 텍스처를 빌렸으면 빌린 번호(`SharedTransientTexturePool`). 무효면 자기 텍스처다
            hashed_string           _aliasOwner{};                                    ///< 텍스처를 빌린 별칭이면 주인 첨부 이름(`allocateAlias`). 비면 자기 텍스처다
            uint8                   _bPlaced{ 0 };                                    ///< 텍스처가 풀의 힙에 겹쳐 놓였다(`allocatePlaced`) — 쓰기 전이 앞에 앨리어싱 배리어가 든다
            uint8                   _bViewSized{ 0 };                                 ///< 풀 크기(나눗수)를 따르는 첨부다 — 뷰 사각형 안에 그린다. 그림자 맵처럼 크기를 따로 준 첨부(`allocateSized`)는 0
            uint8                   _bMemoryless{ 0 };                                ///< 타일 메모리에만 있다(`allocateMemoryless`). SRV 가 없고 읽기 · 복사를 받지 않는다
            RenderResolutionSpace   _space{ RenderResolutionSpace::Render };          ///< 크기를 따르는 공간(렌더 · 출력 — 파이프라인 XML 의 선언). 크기를 따로 준 첨부는 렌더

            /** @brief 셰이더가 읽고 되읽을 수 있는 첨부면 true 입니다. 메모리 없는 첨부와 멀티샘플 첨부는 렌더 타깃으로만 쓴다(SRV 가 없다). */
            [[nodiscard]] bool isShaderReadable() const { return _bMemoryless == 0 && _ops._sampleCount == 1; }
        };

        /**
         * @brief 쓰는 패스가 이만큼 이어서 돌지 않은 첨부(꺼진 효과의 타깃)는 놓습니다. 다시 켜지면 셋업이 다시 만듭니다.
         * @details 모션 블러는 카메라가 서고 움직일 때마다 켜지고 꺼진다. 바로 놓으면 그때마다 만들고 놓기를 되풀이하므로 60 Hz 에서 약 2 초를 둔다.
         *          놓은 GPU 자원은 백엔드의 해제 큐가 앞 프레임들이 끝난 뒤에 지운다(`destroyTexture` → `RHIReleaseQueue` 의 프레임 펜스).
         */
        static constexpr uint32 kIdleFramesBeforeRelease = 120;

        /**
         * @brief 첨부 하나의 쉰 프레임 수를 한 프레임 나아가게 합니다. 놓을 때가 되면 true 입니다(그 프레임에 한 번).
         * @param inoutIdleFrames 쉰 프레임 수입니다. 이번 프레임에 쓰였으면 0 으로 돌아간다.
         */
        static constexpr bool advanceIdleFrames( uint32& inoutIdleFrames, bool bUsedThisFrame )
        {
            inoutIdleFrames = bUsedThisFrame ? 0u : inoutIdleFrames + 1u;
            return inoutIdleFrames == kIdleFramesBeforeRelease;
        }

        /** @brief 프레임 크기 하나를 나눗수로 줄인 크기입니다(올림, 최소 1). 나눗수 0 은 1 로 봅니다. */
        static constexpr uint32 computeScaledExtent( uint32 extent, uint32 divisor )
        {
            const uint32 safeDivisor = divisor > 0u ? divisor : 1u;
            const uint32 scaled      = MathUtil::divideAndRoundUp( extent, safeDivisor );
            return scaled > 0u ? scaled : 1u;
        }

        /**
         * @brief 출력 공간 한 축 @p outputExtent 를 시간 업스케일 렌더 배율 @p renderScale 로 줄인 렌더 공간 크기입니다(반올림, 최소 1, 출력보다 크지 않다).
         * @details 배율 1 이상이면 그대로다 — 두 공간이 같아 업스케일이 없다. 출력이 0 이면 0 이다(풀이 아직 없다).
         */
        static uint32 computeRenderExtent( uint32 outputExtent, float32 renderScale )
        {
            if ( outputExtent == 0u || renderScale >= 1.0f )
                return outputExtent;
            const float32 scaled  = static_cast<float32>( outputExtent ) * ( renderScale > 0.0f ? renderScale : 0.0f ) + 0.5f;
            const uint32  rounded = static_cast<uint32>( scaled );
            return rounded < 1u ? 1u : ( rounded > outputExtent ? outputExtent : rounded );
        }

        /**
         * @brief 다른 뷰와 텍스처를 나누는 풀을 정합니다(추가 뷰). 첨부가 하나도 없을 때만 바꾼다.
         * @details 정하면 `bShareable` 로 만드는 첨부가 거기서 빌린다. 정하지 않으면(주 시점) 모두 자기 텍스처다 — 밖에서 보는 첨부(스크린샷 · 렌더 타깃 목록)가 다른 뷰의 그림이 되지 않는다.
         */
        void setSharedPool( SharedTransientTexturePool* pSharedPool );
        /** @brief 다른 뷰와 텍스처를 나누는 풀(추가 뷰)이면 true 입니다. 빌린 첨부는 다른 뷰가 덮어 써서 지난 프레임 내용을 믿을 수 없다. */
        bool hasSharedPool() const { return _pSharedPool != nullptr; }

        TransientAttachmentPool();
        ~TransientAttachmentPool() = default;

        TransientAttachmentPool( const TransientAttachmentPool& )            = delete;
        TransientAttachmentPool& operator=( const TransientAttachmentPool& ) = delete;

        /** @brief 첨부 하나의 텍스처 서술입니다(`allocateSized` · `allocatePlaced` · 힙 계획의 크기 묻기가 같은 서술을 쓴다). */
        static RHITextureDesc makeTextureDesc( RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, uint32 width, uint32 height, bool bUnorderedAccess );

        /**
         * @brief 앞으로 만들 첨부의 크기입니다 — 렌더 공간(장면)과 출력 공간(TAA 뒤)의 두 크기(언리얼 1 차 · 2 차 화면 배율). 이미 있는 첨부는 바꾸지 않습니다. 크기를 바꾸려면 먼저 놓습니다.
         * @details 시간 업스케일을 쓰지 않으면 둘이 같다. 렌더 크기는 출력 크기보다 크지 않다(부르는 쪽 `FrameViewResources::updateViewTransients` 가 배율로 줄인다).
         */
        void setSize( uint32 renderWidth, uint32 renderHeight, uint32 outputWidth, uint32 outputHeight );
        /** @brief 렌더 공간(장면 패스)의 크기입니다. 지터 · 밉 바이어스 · 뷰 사각형이 이 크기로 잰다. */
        uint32 getWidth() const { return _width; }
        uint32 getHeight() const { return _height; }
        /** @brief 출력 공간(TAA 뒤 후처리 · Present 원본)의 크기입니다. 시간 업스케일을 쓰지 않으면 렌더 크기와 같다. */
        uint32 getOutputWidth() const { return _outputWidth; }
        uint32 getOutputHeight() const { return _outputHeight; }
        /** @brief 공간 @p space 의 한 축 크기입니다. */
        uint32 getExtent( RenderResolutionSpace space, bool bHorizontal ) const
        {
            if ( space == RenderResolutionSpace::Output )
                return bHorizontal ? _outputWidth : _outputHeight;
            return bHorizontal ? _width : _height;
        }
        /** @brief 두 공간의 크기가 다른지(시간 업스케일이 켜졌는지)입니다. */
        bool hasTemporalUpscale() const { return _outputWidth != _width || _outputHeight != _height; }
        /** @brief 크기를 정했으면 true 입니다(`setSize`). 첨부는 그 뒤 도는 패스가 처음 쓸 때 생긴다. */
        bool hasSize() const { return _width > 0; }
        /** @brief 첨부가 하나도 없으면 true 입니다. */
        bool isEmpty() const { return _mapAttachment.empty(); }

        /**
         * @brief 이름으로 첨부를 만듭니다. 크기는 공간 @p space 의 크기를 `resolutionDivisor` 로 나눈 값(올림)입니다.
         * @param bShareable 내용이 이 뷰의 그래프 안에서만 사는 첨부다 — 나누는 풀(`setSharedPool`)이 있으면 빌린다. 지난 프레임 내용을 잇는 첨부(@p ops 가 `Load`)는 이 값과 상관없이 빌리지 않는다.
         * @return 이미 있으면 그대로 true 이고, 못 만들면 경고를 남기고 false 입니다.
         */
        bool allocate( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, RenderResolutionSpace space, uint32 resolutionDivisor,
                       bool bUnorderedAccess = false, bool bShareable = false );
        /**
         * @brief 프레임 크기와 상관없는 크기(width × height)로 첨부를 만듭니다. 그림자 맵처럼 화면이 아니라 빛의 볼륨을 담는 타깃용입니다.
         * @return 이미 있으면 그대로 true 이고, 못 만들면 경고를 남기고 false 입니다.
         */
        bool allocateSized( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, uint32 width, uint32 height, bool bUnorderedAccess = false, bool bShareable = false );
        /**
         * @brief 이미 만든 첨부 @p owner 의 텍스처를 @p name 이 함께 씁니다(앨리어싱 — 레벨 수명이 겹치지 않고 서술이 같은 첨부, `RenderGraphAliasPlan::make`).
         * @details 별칭은 자기 로드 · 저장 · 클리어 값(@p ops)과 자기 클리어 기록(`markCleared` 의 이름 키)을 가진다 — 처음 쓰는 패스가 자기 값으로 지운다. 텍스처 · SRV · RW 는
         *          주인 것이라 별칭을 지워도 놓지 않는다. 주인은 별칭이 있는 동안 쉬어도 놓지 않는다(`releaseIfIdle`).
         * @return 주인이 없으면 false 이고 아무것도 하지 않는다(부르는 쪽이 자기 텍스처로 만든다). 이미 있으면 true 다.
         */
        bool allocateAlias( const hashed_string& name, const hashed_string& owner, const RHIAttachmentOps& ops );
        /**
         * @brief 한 렌더 패스 묶음 안에서만 쓰는 첨부(`RenderPassAttachment::isMemoryless`)를 메모리 없는 텍스처로 만듭니다. 크기는 `allocate` 와 같다.
         * @details SRV 를 걸지 않고 빌리지 않는다(타일 메모리는 뷰끼리 나눌 바이트가 없다). 능력 `_bLazilyAllocatedMemory` 가 있는 장치만 부른다(팩토리가 검사한다).
         * @return 이미 있으면 그대로 true 이고, 못 만들면 경고를 남기고 false 입니다.
         */
        bool allocateMemoryless( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, RenderResolutionSpace space, uint32 resolutionDivisor );
        /**
         * @brief 풀의 힙(@p heapBytes, 처음 부를 때 만든다)의 @p offsetBytes 에 첨부를 놓습니다(서술이 다른 첨부와 바이트를 나눈다, `RenderGraphMemoryPlan`). 능력 `_bPlacedTextures` 가 있는 백엔드만 부른다.
         * @return 힙이나 텍스처를 만들지 못하면 false 이고 아무것도 남기지 않는다(부르는 쪽이 `allocate` 로 자기 텍스처를 만든다 — 힙은 메모리 절약이지 그림이 다르지 않다).
         */
        bool allocatePlaced( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, const RHIAttachmentOps& ops, RenderResolutionSpace space, uint32 resolutionDivisor, uint64 heapBytes,
                             uint64 offsetBytes );
        /**
         * @brief 이름의 첨부(텍스처 + SRV)입니다. 원본을 가리키는 이름(`forward`)은 원본의 첨부입니다. 없으면 빈 값입니다.
         * @details 풀 안 원소의 참조라 값 복사가 없다. `allocate*` · `release*` · `clear` 가 맵을 바꾸면 못 쓰니 그 사이에 쥐지 않는다(기록 · 읽기 구간에서만 쓴다).
         */
        const Attachment& find( const hashed_string& name ) const;
        /** @brief 이름의 텍스처 핸들입니다. 원본을 가리키는 이름은 원본의 핸들입니다. 없으면 0 입니다. */
        RHITextureHandle findTexture( const hashed_string& name ) const;
        /**
         * @brief 이름이 가리키는 원본을 따라가지 않고 그 이름으로 만든 첨부입니다(그래프 배리어용 — 원본의 상태는 원본 이름의 배리어가 맡는다). 없으면 nullptr 입니다.
         * @details 텍스처 핸들과 힙 배치 여부(`_bPlaced`)를 해시 한 번으로 함께 읽는다. 참조 수명은 `find` 와 같다.
         */
        const Attachment* findOwn( const hashed_string& name ) const;
        /** @brief 그 이름으로 만든 첨부가 있는지 반환합니다(원본을 가리키는지와 상관없다). */
        bool contains( const hashed_string& name ) const { return _mapAttachment.find( name ) != _mapAttachment.end(); }

        /**
         * @brief 이번 프레임에 @p name 이 @p source 의 첨부를 가리키게 합니다(꺼진 효과의 출력 — `RenderPassTraitFlag::BypassesToSource`).
         * @details @p source 가 다시 다른 이름을 가리키면 끝까지 따라간다(꺼진 효과가 잇달아 있을 때). 고리는 로드 검증이 막는다(출력은 그 패스만 쓴다).
         * @return 가리키는 곳이 바뀌었으면 true 입니다.
         */
        bool forward( const hashed_string& name, const hashed_string& source );
        /**
         * @brief 이번 프레임에 @p name 이 아무 첨부도 가리키지 않게 합니다(꺼진 SSAO처럼 원본이 없는 효과, 읽는 패스가 모두 꺼져 기록하지 않는 패스의 출력).
         * @details `find` 는 빈 값이고 `resolveName` 은 빈 이름이다. 읽는 쪽은 그 역할을 바인딩하지 않아 셰이더의 기본값(AO = 1)을 쓴다.
         * @return 가리키는 곳이 바뀌었으면 true 입니다.
         */
        bool markAbsent( const hashed_string& name ) { return forward( name, hashed_string{} ); }
        /** @brief @p name 이 다시 자기 첨부를 쓰게 합니다. @return 바뀌었으면 true 입니다. */
        bool stopForward( const hashed_string& name );
        /** @brief @p name 이 지금 원본을 가리키거나 비어 있으면 true 입니다(그 이름을 쓰는 패스는 기록하지 않는다). */
        bool isForwarded( const hashed_string& name ) const { return _mapForward.find( name ) != _mapForward.end(); }
        /** @brief 가리키는 곳을 끝까지 따라간 이름입니다. 가리키지 않으면 @p name 그대로, 비어 있으면(`markAbsent`) 빈 이름입니다. */
        hashed_string resolveName( const hashed_string& name ) const;
        /** @brief 전체 첨부입니다. 레지스트리 등록이나 Present 소스 선택처럼 목록을 훑는 곳에서 씁니다. */
        const unordered_map<hashed_string, Attachment>& getAll() const { return _mapAttachment; }

        /** @brief 모두 놓고 비웁니다. 디바이스가 살아 있을 때 부릅니다. 텍스처 SRV 는 텍스처용 해제로 돌려줍니다(버퍼용과 인덱스 공간이 다릅니다). */
        void release( IRHIDevice* pDevice );
        /**
         * @brief 그 이름으로 만든 첨부의 쉰 프레임 수를 나아가게 하고, `kIdleFramesBeforeRelease` 프레임 이어서 쓰이지 않았으면 놓습니다. 셋업(기록 전)에서 프레임마다 부릅니다.
         * @return 이번에 놓았으면 true 입니다. 첨부가 없거나 프레임을 넘어 내용을 잇는 첨부(`Load`)면 false 입니다.
         */
        bool releaseIfIdle( IRHIDevice* pDevice, const hashed_string& name, bool bUsedThisFrame );
        /** @brief 디바이스가 이미 사라졌을 때 부릅니다. 핸들만 잊습니다. */
        void clear();

        /**
         * @brief 이 첨부를 이번 프레임에 처음 건드리는 것이면 표시하고 true 를 반환합니다.
         * @details 반환값이 곧 "Clear 로 열어도 되는가" 입니다. 같은 레벨의 패스들이 동시에 부르므로
         *          조회와 표시가 한 임계 구역이어야 합니다. 나눠 놓으면 두 패스가 같은 첨부를 둘 다
         *          Clear 로 열어 앞 패스의 결과를 지웁니다.
         */
        bool markCleared( const hashed_string& key );
        /** @brief 이번 프레임의 클리어 기록을 비웁니다(프레임 시작). */
        void resetCleared();

    private:
        /** @brief `allocateSized` 의 몸통입니다. 이미 있거나 만든 첨부를 돌려주고 못 만들면 nullptr 입니다(`allocate` 가 같은 이름을 다시 찾지 않고 칸을 채운다). */
        Attachment* createSized( IRHIDevice* pDevice, const hashed_string& name, RHIFormat format, bool bDepth, const RHIAttachmentOps& ops, uint32 width, uint32 height, bool bUnorderedAccess,
                                 bool bShareable );
        /** @brief 첨부의 텍스처를 놓습니다 — 빌린 것은 돌려주고, 별칭은 아무것도 하지 않습니다. */
        void releaseAttachment( IRHIDevice* pDevice, const Attachment& attachment );

    private:
        /// @brief 이름은 대소문자를 무시한다(`hashed_string`). 대소문자만 다른 첨부는 파이프라인 로드가 거절한다(`RenderPipelineAsset`).
        unordered_map<hashed_string, Attachment> _mapAttachment;
        /// @brief 꺼진 효과의 출력 이름 → 그 원본 이름입니다(`forward`). 뷰가 프레임마다 정하고 패스 기록 중에는 읽기만 한다.
        unordered_map<hashed_string, hashed_string> _mapForward;
        mutable mutex                               _clearedMutex;
        /// @brief 이번 프레임에 이미 클리어한 첨부들입니다. 병렬 패스가 동시에 갱신하므로 _clearedMutex 로 보호합니다.
        vector<hashed_string> _listClearedThisFrame SW_GUARDED_BY( _clearedMutex );
        uint32                                      _width; ///< 렌더 공간
        uint32                                      _height;
        uint32                                      _outputWidth; ///< 출력 공간
        uint32                                      _outputHeight;
        /// @brief 서술이 다른 첨부를 겹쳐 놓는 힙입니다(`allocatePlaced`). 없으면 0 — 놓인 텍스처가 각자 힙을 붙들어 `release` 가 핸들을 먼저 놓아도 된다.
        RHITransientHeapHandle      _heap;
        SharedTransientTexturePool* _pSharedPool; ///< 다른 뷰와 나누는 텍스처 풀(없으면 nullptr)
    };
} // namespace sw
