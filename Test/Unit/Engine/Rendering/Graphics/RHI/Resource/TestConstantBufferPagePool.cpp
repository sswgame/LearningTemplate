/**
 * @file TestConstantBufferPagePool.cpp
 * @brief 상수 버퍼 페이지 풀(감사 R-4 ③)이 페이지 · 구간 디스크립터 · 전용 버퍼를 맞는 차례로 만들고 돌려주는가입니다(nogpu).
 * @details 디바이스는 가짜(`FakeRHIDevice.h` — 렌더 스레드가 없어 `releaseHandle` 이 바로 팩토리에 간다), 팩토리는 번호를 내고 사건을 적는 `FakePageFactory` 다.
 *          실패 주입(페이지 만들기 · 등록)으로 칸이 할당기에 돌아가는지도 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Resource/ConstantBufferPagePool.h"
#include "Engine/Rendering/Graphics/RHI/Resource/ConstantBufferPoolSlice.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestConstantBufferPagePool )

using namespace sw;

namespace
{
    /** @struct ConstantBufferPoolSliceTestAccess @brief `ConstantBufferPoolSlice` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ConstantBufferPoolSliceTestAccess
    {
        static constexpr const utf8* kRecordField = "_record";

        static const RHIBufferSlice&     getRange( const ConstantBufferPoolSlice& self ) { return test::ReflectedFieldRead::readReference<ConstantBufferSliceRecord>( self, kRecordField )._range; }
        static const ConstantBufferSlot& getSlot( const ConstantBufferPoolSlice& self ) { return test::ReflectedFieldRead::readReference<ConstantBufferSliceRecord>( self, kRecordField )._slot; }
    };

    /** @brief 팩토리 사건 하나입니다 — 'P'(페이지 · 전용 버퍼 만들기, 값 = 크기) · 'R'(구간 등록, 값 = 번호) · 'U'(번호 해제) · 'D'(버퍼 부수기, 값 = 핸들). */
    struct FactoryEvent
    {
        utf8   _type;
        uint64 _value;

        bool operator==( const FactoryEvent& other ) const { return _type == other._type && _value == other._value; }
    };

    /** @brief 버퍼 핸들 · 번호를 차례로 내고 사건을 적는 팩토리입니다. 쓰지 않는 가상 함수는 0 · false 다. */
    class FakePageFactory final : public test::FakeRHIDevice
    {
    public:
        vector<FactoryEvent>   _listEvent;
        uint64                 _nextBuffer{ 100 }; ///< 다음에 낼 버퍼 핸들의 packed 값
        uint32                 _nextIndex{ 1 };
        uint32                 _pageBytes{ 0 }; ///< 만든 페이지 가운데 가장 큰 바이트
        bool                   _bFailPage{ false };
        bool                   _bFailRegister{ false };
        RHIBufferSlice         _lastRegistered;
        vector<RHIBufferSlice> _listWritten; ///< 쓰기로 받은 구간(받은 순서)

        // 기반에서 공개인 전송 훅
        AsyncLoadState pollTransfer( RHITransferTicket ) override { return AsyncLoadState::Failed; }
        bool           takeTextureReadback( RHITransferTicket, vector<uint8>& ) override { return false; }
        void           discardTextureReadback( RHITransferTicket ) override {}

    protected: // 나머지 훅은 기반처럼 보호 구역이다(테스트는 `RHIDeviceTestAccess` 로 부른다)
        RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) override
        {
            const uint32 size = desc._sizeBytes;
            if ( desc._type != RHIBufferType::ConstantPage || _bFailPage )
                return nullptr;
            _listEvent.push_back( FactoryEvent{ 'P', size } );
            _pageBytes = _pageBytes > size ? _pageBytes : size;
            return RHIBufferHandle{ _nextBuffer++ };
        }
        RHIBufferSRVIndex registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override
        {
            if ( _bFailRegister )
                return kInvalidDescriptorIndex;
            _lastRegistered = slice;
            _listEvent.push_back( FactoryEvent{ 'R', _nextIndex } );
            return RHIBufferSRVIndex{ _nextIndex++ };
        }
        bool unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override
        {
            _listEvent.push_back( FactoryEvent{ 'U', index.getValue() } );
            return true;
        }
        uint64 findBufferAccessBytesNative( RHIBufferHandle ) const override { return _pageBytes; }
        void   writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override
        {
            _listWritten.push_back( RHIBufferSlice{ write.getBuffer(), write.getOffset(), static_cast<uint32>( write.getCapacity() ) } );
        }

        RHISubmitResult        updateBufferRegionsNative( const RHICheckedBufferRegions& ) override { return RHISubmitResult::Accepted; }
        bool                   pollTextureTransferReadyNative() override { return true; }
        RHITransferSubmit      submitTextureUploadNative( const RHICheckedTextureUpload& ) override { return RHITransferSubmit::makeRejected(); }
        RHITransferSubmit      submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& ) override { return RHITransferSubmit::makeRejected(); }
        RHITransferSubmit      submitTextureReadbackNative( const RHICheckedTextureReadback& ) override { return RHITransferSubmit::makeRejected(); }
        RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc&, const RHICompiledGraphicsStages& ) override { return nullptr; }
        RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage&, string_view ) override { return nullptr; }
        [[nodiscard]] bool     readReadbackBufferNative( RHIBufferHandle, uint32, void* ) override { return false; }
        RHITextureHandle       createTextureNative( const RHITextureDesc& ) override { return nullptr; }
        RHITextureSRVIndex     registerBindlessTextureNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
        bool                   rebindBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        RHITextureSRVIndex     reserveBindlessTextureIndexNative() override { return kInvalidDescriptorIndex; }
        bool                   activateReservedBindlessTextureNative( RHITextureSRVIndex, RHITextureHandle ) override { return false; }
        uint64                 findAllocationBytesNative( RHIBufferHandle ) const override { return kRHIMemoryUnknownBytes; }
        uint64                 findAllocationBytesNative( RHITextureHandle, const RHITextureDesc& ) const override { return kRHIMemoryUnknownBytes; }
        bool                   describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override
        {
            outInfo._bShaderResource      = SW_TRUE;
            outInfo._bUnorderedAccess     = SW_TRUE;
            outInfo._bFirstUploadComplete = SW_TRUE;
            return texture != nullptr;
        }
        bool                    unregisterBindlessTextureNative( RHITextureSRVIndex ) override { return true; }
        RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle ) override { return kInvalidDescriptorIndex; }
        RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle ) override { return kInvalidDescriptorIndex; }
        bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex ) override { return true; }

        [[nodiscard]] bool destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& ) override
        {
            _listEvent.push_back( FactoryEvent{ 'D', buffer.getPacked() } );
            return true;
        }
        [[nodiscard]] bool destroyTextureNative( RHITextureHandle, RHIReleasedResource& ) override { return true; }
        [[nodiscard]] bool destroyPipelineStateNative( RHIPipelineStateHandle, RHIReleasedResource& ) override { return true; }
    };

    /** @brief 적힌 사건이 @p listExpected 와 같은지 봅니다. */
    bool hasEvents( const FakePageFactory& factory, const vector<FactoryEvent>& listExpected )
    {
        if ( factory._listEvent.size() != listExpected.size() )
            return false;
        for ( size_t index = 0; index < listExpected.size(); ++index )
        {
            if ( ( factory._listEvent[index] == listExpected[index] ) == false )
                return false;
        }
        return true;
    }

    constexpr uint64 kPageBytes = ConstantBufferSlotAllocator::kPageBytes;

    /**
     * @brief 기록 중인 프레임을 내고 GPU 가 끝낸 것으로 본 뒤(가짜 펜스) 다음 프레임을 엽니다. 그 프레임에 놓은 구간을 다시 쓸 수 있다.
     * @details 실제 백엔드는 완료를 `beginFrame` 의 칸 거두기(또는 `waitIdle`)에서만 알기 때문에 다시 쓰는 쓰기는 늘 다음 프레임 안이다. 프레임을 열지 않으면 쓰기 기록이 같은 프레임의 이중 쓰기로 본다.
     */
    void passReuseDelay( test::FakeRHIDevice& device )
    {
        device.completeGPUFrames();
        device.beginFrame();
    }

    /** @brief 0 으로 찬 @p size 바이트를 씁니다. */
    bool writeZeros( ConstantBufferPagePool& pool, test::FakeRHIDevice& device, uint32 size, ConstantBufferPoolSlice& inoutSlice )
    {
        const vector<uint8> bytes( size, 0 );
        return pool.write( device, bytes.data(), size, inoutSlice );
    }
} // namespace

/**
 * @brief [ConstantBufferPagePoolTest] 쓸 때마다 새 구간을 받는다 — 같은 프레임의 두 번째 값이 첫 값의 구간을 덮지 않고, 놓은 칸 · 디스크립터는 그 프레임이 GPU 에서 끝난 뒤에 다시 쓴다
 * @details 예전 풀은 같은 구간을 덮어썼고 놓은 칸을 곧바로 다시 내줬다 — 이미 기록한 드로우가 새 값을 읽었다(DX12 · Vulkan · GL 프레임 칸 · WebGPU 큐 쓰기 · DX11 NO_OVERWRITE).
 *          변이: 옛 구간을 그대로 쓰면 둘째 단언이, 놓은 칸을 곧바로 돌려주면 넷째 쓰기가 첫 칸을 받아 단언과 쓰기 기록(`RHIContractValidator::recordConstantBufferWrite`)이 진다.
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, EachWriteGetsItsOwnRangeUntilTheGPUIsDone )
{
    FakePageFactory         device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();

    device.beginFrame();
    ConstantBufferPoolSlice slice;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) );
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'P', kPageBytes},
                                           {'R',          1}
    } ) );
    SW_EXPECT_EQUAL( 0u, ConstantBufferPoolSliceTestAccess::getRange( slice )._offset );
    SW_EXPECT_EQUAL( 256u, ConstantBufferPoolSliceTestAccess::getRange( slice )._size );
    SW_EXPECT_TRUE( slice.getDevice() == &device );

    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) ); // 같은 프레임의 다른 값
    SW_EXPECT_EQUAL( 256u, ConstantBufferPoolSliceTestAccess::getRange( slice )._offset );
    SW_EXPECT_EQUAL( RHIBufferSRVIndex{ 2 }, slice.getDescriptorIndex() );

    ConstantBufferPoolSlice other;
    slice.reset();
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, other ) ); // 방금 놓은 칸을 받지 않는다
    SW_EXPECT_EQUAL( 512u, ConstantBufferPoolSliceTestAccess::getRange( other )._offset );
    SW_EXPECT_EQUAL( 1u, pool.getOpenPageCount() );
    device.endFrame();

    device._listEvent.clear();
    passReuseDelay( device );
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) ); // 놓은 칸 둘이 돌아왔다
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'U', 1},
                                           {'U', 2},
                                           {'R', 4}
    } ) );
    SW_EXPECT_TRUE( ConstantBufferPoolSliceTestAccess::getRange( slice )._offset < 512u );
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), device._listWritten.size() );
    slice.reset();
    other.reset();
    pool.releaseAllPages( device );
}

/**
 * @brief [ConstantBufferPagePoolTest] 놓은 구간은 놓을 때 기록 중이던 프레임의 완료 시리얼 전에는 다시 주지 않고, 완료 뒤에는 준다(가짜 펜스)
 * @details 변이: 낸 시리얼이나 프레임 수로 판정하면 완료 전에 칸이 돌아와 첫 단언이 진다(GPU 가 아직 읽는다).
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, RetiredRangeStaysUntilItsFrameCompletes )
{
    FakePageFactory         device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();

    device.beginFrame();
    ConstantBufferPoolSlice neighbor; // 페이지를 열어 둔다
    ConstantBufferPoolSlice slice;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, neighbor ) );
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) );
    const uint32 retiredOffset = ConstantBufferPoolSliceTestAccess::getRange( slice )._offset;
    const uint64 retiredSerial = device._frameFenceRing.getRecordingSerial();
    slice.reset();
    device.endFrame();
    for ( uint32 frame = 0; frame < RHIFrameFenceRing::kSlotCount; ++frame )
    {
        (void)device._frameFenceRing.markSubmitted(); // 닫은 프레임을 낸다 — 낸 프레임이 쌓이지만 GPU 는 아직 끝내지 않았다
        device.beginFrame();
        ConstantBufferPoolSlice probe;
        SW_REQUIRE_TRUE( writeZeros( pool, device, 200, probe ) );
        SW_EXPECT_TRUE( ConstantBufferPoolSliceTestAccess::getRange( probe )._offset != retiredOffset );
        device.endFrame();
    }
    device._frameFenceRing.markCompleted( retiredSerial );
    device.beginFrame();
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) );
    SW_EXPECT_EQUAL( retiredOffset, ConstantBufferPoolSliceTestAccess::getRange( slice )._offset );
    device.endFrame();
    slice.reset();
    neighbor.reset();
    pool.releaseAllPages( device );
}

/**
 * @brief [ConstantBufferPagePoolTest] 페이지를 만들지 못하거나 구간을 등록하지 못하면 false 이고 칸은 할당기에 돌아간다(열린 페이지 0, 만든 페이지는 부순다). 든 구간은 그대로다
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, FailuresReturnTheSlot )
{
    FakePageFactory         device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();
    // 실패를 일부러 넣는다 — 페이지 만들기 실패 · 구간 등록 실패 · 널 데이터가 오류 한 줄씩 남긴다.
    SW_EXPECT_LOG( "ConstantBufferPagePool.CouldNotCreatePage" );
    SW_EXPECT_LOG( "ConstantBufferPagePool.CouldNotRegisterSlice" );
    SW_EXPECT_LOG( "RHI.BindlessRegisterFailed" );
    SW_EXPECT_LOG( "ConstantBufferPagePool.WriteInvalid" );

    ConstantBufferPoolSlice slice;
    device._bFailPage = true;
    SW_EXPECT_FALSE( writeZeros( pool, device, 200, slice ) );
    SW_EXPECT_FALSE( slice.isValid() );
    SW_EXPECT_EQUAL( 0u, pool.getOpenPageCount() );
    SW_EXPECT_TRUE( device._listEvent.empty() );

    device._bFailPage     = false;
    device._bFailRegister = true;
    SW_EXPECT_FALSE( writeZeros( pool, device, 200, slice ) );
    SW_EXPECT_FALSE( slice.isValid() );
    SW_EXPECT_EQUAL( 0u, pool.getOpenPageCount() );
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'P', kPageBytes},
                                           {'D',        100}
    } ) );
    SW_EXPECT_TRUE( device._listWritten.empty() );

    device._bFailRegister = false;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, slice ) ); // 실패 뒤에도 같은 칸 번호를 다시 쓴다
    SW_EXPECT_EQUAL( 0u, ConstantBufferPoolSliceTestAccess::getSlot( slice )._pageIndex );
    SW_EXPECT_EQUAL( 0u, ConstantBufferPoolSliceTestAccess::getSlot( slice )._offset );

    SW_EXPECT_FALSE( pool.write( device, nullptr, 16, slice ) );
    SW_EXPECT_TRUE( slice.isValid() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), device._listWritten.size() );
    slice.reset();
    pool.releaseAllPages( device );
}

/**
 * @brief [ConstantBufferPagePoolTest] 등급 밖(4096 B 초과)은 전용 버퍼 하나와 그 전체 구간이다. 전용 ↔ 등급 칸을 오가며 놓은 디스크립터 · 전용 버퍼 · 빈 페이지는 경계가 지난 뒤 놓인다
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, MovesBetweenDedicatedAndClassSlots )
{
    FakePageFactory         device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();

    ConstantBufferPoolSlice slice;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 5000, slice ) );
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'P', 5120},
                                           {'R',    1}
    } ) ); // 256 B 로 올린 크기
    SW_EXPECT_FALSE( ConstantBufferPoolSliceTestAccess::getSlot( slice ).isValid() );
    SW_EXPECT_EQUAL( 0u, ConstantBufferPoolSliceTestAccess::getRange( slice )._offset );
    SW_EXPECT_EQUAL( 5120u, device._lastRegistered._size );
    SW_EXPECT_EQUAL( 0u, pool.getOpenPageCount() );

    device._listEvent.clear();
    SW_REQUIRE_TRUE( writeZeros( pool, device, 100, slice ) ); // 등급 칸으로 — 옛 전용 버퍼는 남는다
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'P', kPageBytes},
                                           {'R',          2}
    } ) );
    SW_EXPECT_TRUE( ConstantBufferPoolSliceTestAccess::getSlot( slice ).isValid() );

    device._listEvent.clear();
    passReuseDelay( device );
    SW_REQUIRE_TRUE( writeZeros( pool, device, 9000, slice ) ); // 다시 전용 — 첫 전용 버퍼가 이제 놓인다
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'U',    1},
                                           {'D',  100},
                                           {'P', 9216},
                                           {'R',    3}
    } ) );
    SW_EXPECT_EQUAL( 1u, pool.getOpenPageCount() ); // 놓은 등급 칸의 페이지는 아직 읽힌다

    device._listEvent.clear();
    passReuseDelay( device );
    SW_REQUIRE_TRUE( writeZeros( pool, device, 9000, slice ) );
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'U',    2},
                                           {'D',  101},
                                           {'P', 9216},
                                           {'R',    4}
    } ) );
    SW_EXPECT_EQUAL( 0u, pool.getOpenPageCount() );
    slice.reset();
    pool.releaseAllPages( device );
}

/**
 * @brief [ConstantBufferPagePoolTest] `releaseAllPages`(디바이스 종료)가 놓은 구간과 남은 페이지를 모두 돌려준다. `detach` 은 아무것도 돌려주지 않는다
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, ReleaseAllPagesReturnsOpenPages )
{
    FakePageFactory         device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();

    ConstantBufferPoolSlice first;
    ConstantBufferPoolSlice second;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, first ) );
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, second ) );
    SW_EXPECT_EQUAL( 1u, pool.getOpenPageCount() );
    SW_EXPECT_EQUAL( 256u, ConstantBufferPoolSliceTestAccess::getRange( second )._offset );

    device._listEvent.clear();
    first.reset();
    SW_EXPECT_FALSE( first.isValid() );
    second.detach(); // 디바이스가 사라졌을 때처럼 핸들만 잊는다
    SW_EXPECT_TRUE( device._listEvent.empty() );
    pool.releaseAllPages( device );
    SW_EXPECT_TRUE( hasEvents( device, {
                                           {'U',   1},
                                           {'D', 100}
    } ) );
    SW_EXPECT_EQUAL( 0u, pool.getOpenPageCount() );
}

/**
 * @brief [ConstantBufferPagePoolTest] 기본 가짜 장치는 페이지를 CPU 메모리로 만들고, 구간 쓰기가 그 구간 오프셋에 내용을 남긴다
 * @details 렌더러 단위 테스트(엔진 상수 링)가 이 장치에 선다. 변이: 페이지 생성이 nullptr 이거나 쓰기가 오프셋을 무시하면 진다.
 */
SW_TEST_CASE( ConstantBufferPagePoolTest, BaseFakeDeviceKeepsWrittenBytesAtTheSliceOffset )
{
    test::FakeRHIDevice     device;
    ConstantBufferPagePool& pool = device.getConstantBufferPagePool();

    const uint32            arrValue[4]{ 1, 2, 3, 4 };
    ConstantBufferPoolSlice first;
    ConstantBufferPoolSlice second;
    SW_REQUIRE_TRUE( writeZeros( pool, device, 200, first ) );
    SW_REQUIRE_TRUE( pool.write( device, arrValue, sizeof( arrValue ), second ) );
    const RHIBufferSlice                           range = ConstantBufferPoolSliceTestAccess::getRange( second );
    const test::FakeRHIDevice::FakeConstantBuffer* pPage = device.findConstantBuffer( range._buffer );
    SW_REQUIRE_TRUE( pPage != nullptr );
    SW_EXPECT_EQUAL( 256u, range._offset );
    SW_EXPECT_EQUAL( kPageBytes, static_cast<uint64>( pPage->_listByte.size() ) );
    SW_EXPECT_TRUE( Memory::compare( pPage->_listByte.data() + range._offset, arrValue, sizeof( arrValue ) ) == 0 );

    first.reset();
    second.reset();
    pool.releaseAllPages( device );
}

SW_TEST_FILE_END()
