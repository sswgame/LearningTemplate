#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/SPIRVWebGPUPatch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

namespace sw
{
    namespace
    {
        struct SPIRVWebGPUPatchInternal
        {
            /** @brief 저장 텍스처 변수 하나에 하는 접근입니다. */
            struct ImageAccess
            {
                uint32 _variableID{ 0 };
                uint8  _bRead{ SW_FALSE };
                uint8  _bWritten{ SW_FALSE };
            };
        };
    } // namespace

    void SPIRVWebGPUPatch::apply( vector<uint8>& inoutBytecode )
    {
        using ImageAccess                            = SPIRVWebGPUPatchInternal::ImageAccess;
        constexpr uint32              kStorageImage  = 2u; // OpTypeImage 의 Sampled 피연산자 — 샘플러 없이 읽고 쓰는 이미지
        constexpr uint32              kDecorateWords = 3u;
        const uint32* const           pWord          = reinterpret_cast<const uint32*>( inoutBytecode.data() );
        unordered_set<uint32>         uniqueImageType; // 저장 이미지 타입과 그 포인터 타입
        vector<ImageAccess>           listAccess;      // 저장 텍스처 변수(선언 차례)
        unordered_map<uint32, size_t> mapImage;        // 변수 · 변수를 읽은 이미지 값 → `listAccess` 의 번호
        size_t                        insertAt = 0;    // 첫 장식의 낱말 위치 — 바인딩 변수는 늘 장식을 가진다
        const bool                    bWhole   = ShaderReflectionUtil::forEachSPIRVInstruction( pWord, ShaderReflectionUtil::getValidSPIRVWordCount( inoutBytecode ), [&]( const uint32* pInst, uint32 length, SPIRVOp opcode )
        {
            const auto markAccess = [&mapImage, &listAccess]( uint32 id, bool bRead, bool bWritten )
            {
                const auto it = mapImage.find( id );
                if ( it == mapImage.end() )
                    return;
                ImageAccess& access = listAccess[it->second];
                access._bRead |= static_cast<uint8>( bRead ? SW_TRUE : SW_FALSE );
                access._bWritten |= static_cast<uint8>( bWritten ? SW_TRUE : SW_FALSE );
            };
            switch ( opcode )
            {
                case SPIRVOp::Decorate:
                {
                    if ( insertAt == 0 )
                        insertAt = static_cast<size_t>( pInst - pWord );
                    break;
                }
                case SPIRVOp::TypeImage: // (결과, 표본 타입, 차원, 깊이, 배열, 다중 표본, Sampled, 형식)
                {
                    if ( length >= 9 && pInst[7] == kStorageImage )
                        uniqueImageType.insert( pInst[1] );
                    break;
                }
                case SPIRVOp::TypePointer: // (결과, 저장 클래스, 타입)
                {
                    if ( length >= 4 && ContainerUtil::contains( uniqueImageType, pInst[3] ) )
                        uniqueImageType.insert( pInst[1] );
                    break;
                }
                case SPIRVOp::Variable: // (포인터 타입, 결과, 저장 클래스)
                {
                    if ( length >= 4 && ContainerUtil::contains( uniqueImageType, pInst[1] ) )
                    {
                        mapImage[pInst[2]] = listAccess.size();
                        listAccess.push_back( ImageAccess{ pInst[2], SW_FALSE, SW_FALSE } );
                    }
                    break;
                }
                case SPIRVOp::Load: // (결과 타입, 결과, 포인터)
                {
                    const auto it = length >= 4 ? mapImage.find( pInst[3] ) : mapImage.end();
                    if ( it != mapImage.end() )
                    {
                        const size_t accessIndex = it->second; // 넣기가 반복자를 무효로 만든다
                        mapImage[pInst[2]]       = accessIndex;
                    }
                    break;
                }
                case SPIRVOp::ImageRead: // (결과 타입, 결과, 이미지, 좌표)
                {
                    if ( length >= 5 )
                        markAccess( pInst[3], true, false );
                    break;
                }
                case SPIRVOp::ImageWrite: // (이미지, 좌표, 텍셀)
                {
                    if ( length >= 4 )
                        markAccess( pInst[1], false, true );
                    break;
                }
                case SPIRVOp::ImageTexelPointer: // (결과 타입, 결과, 이미지 포인터, …) — 원자 연산은 읽고 쓴다
                {
                    if ( length >= 4 )
                        markAccess( pInst[3], true, true );
                    break;
                }
                default:
                {
                    break;
                }
            }
        } );
        if ( bWhole == false || insertAt == 0 )
            return; // 깨진 모듈은 건드리지 않는다
        vector<uint32> listInsert;
        for ( const ImageAccess& access : listAccess )
        {
            if ( access._bRead == access._bWritten )
                continue; // 둘 다 하거나(r32 만 된다 — `WebGPUShaderContainer::validateStorageAccess`) 쓰이지 않는다
            listInsert.push_back( ( kDecorateWords << 16 ) | static_cast<uint32>( SPIRVOp::Decorate ) );
            listInsert.push_back( access._variableID );
            listInsert.push_back( static_cast<uint32>( access._bWritten != SW_FALSE ? SPIRVDecoration::NonReadable : SPIRVDecoration::NonWritable ) );
        }
        if ( listInsert.empty() )
            return;
        const uint8* const pInsert = reinterpret_cast<const uint8*>( listInsert.data() );
        inoutBytecode.insert( inoutBytecode.begin() + static_cast<std::ptrdiff_t>( insertAt * sizeof( uint32 ) ), pInsert, pInsert + listInsert.size() * sizeof( uint32 ) );
    }
} // namespace sw
