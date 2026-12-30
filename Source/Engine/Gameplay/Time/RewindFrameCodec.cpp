#include "pch.h"

#include "Engine/Gameplay/Time/RewindFrameCodec.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct RewindFrameCodecInternal
        {
            /** @brief 프레임 앞머리의 루트 트랜스폼입니다. 위치는 원점 0 기준이라 월드 원점이 옮겨져도 같은 자리입니다. */
            struct RootPose
            {
                float3 _position{};
                float3 _rotation{};
                float3 _scale{};
            };

            static constexpr size_t kHeaderByteCount = sizeof( RootPose ) + sizeof( uint32 ); ///< 루트 트랜스폼 + PROPERTY 덩이 크기

            /** @brief 프레임 속 컴포넌트 하나의 머리입니다. 뒤에 PROPERTY 바이트가 `_byteCount` 만큼 옵니다. */
            struct PropertyEntry
            {
                uint64 _componentID{ 0 };
                uint64 _byteCount{ 0 }; ///< 64 비트라 머리에 채움 바이트가 없다
            };

            /** @brief @p component 의 저장하는 PROPERTY(`Snapshot` 목적)를 @p outBytes 에 새로 씁니다. */
            [[nodiscard]] static bool writeProperties( const Component& component, vector<uint8>& outBytes )
            {
                const TypeInfo* const pTypeInfo = component.getTypeInfo();
                outBytes.clear();
                return pTypeInfo != nullptr &&
                       BinarySerializer::serialize( &component, *pTypeInfo, outBytes, SerializeWriteParams{}, SerializeContext::getDefault( SerializePurpose::Snapshot ) );
            }

            /** @brief 저장하는 PROPERTY 하나의 이름과 바이트입니다. 되살리기 앞뒤를 견줘 달라진 칸만 알립니다. */
            struct PropertyBytes
            {
                hashed_string _name{};
                vector<uint8> _bytes{};
            };

            static void writeEachProperty( const Component& component, vector<PropertyBytes>& outListProperty )
            {
                const TypeInfo&         typeInfo = *component.getTypeInfo();
                const SerializeContext& context  = SerializeContext::getDefault( SerializePurpose::Snapshot );
                outListProperty.clear();
                typeInfo.forEachProperty( [&]( const PropertyInfo& prop )
                {
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                        return;
                    PropertyBytes property{ prop._name, {} };
                    // 못 쓰는 칸은 `writeProperties` 가 먼저 거른다
                    if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ &component }, property._bytes, context ) )
                        outListProperty.push_back( std::move( property ) );
                } );
            }
        };
    } // namespace

    RewindFrameCodec::RewindFrameCodec( const Component& recorder )
        : _recorder{ recorder }
        , _object{ recorder.getOwner() }
    {
    }

    optional<float3> RewindFrameCodec::findRootPosition( const vector<uint8>& frame )
    {
        RewindFrameCodecInternal::RootPose pose{};
        if ( frame.size() < sizeof( pose ) )
            return nullopt;
        Memory::copy( &pose, frame.data(), sizeof( pose ) );
        return pose._position;
    }

    bool RewindFrameCodec::write( bool bWithProperties, vector<uint8>& outFrame ) const
    {
        using Internal = RewindFrameCodecInternal;
        Internal::RootPose          pose{};
        const SceneComponent* const pRoot = _object.getPrimarySceneComponent();
        if ( pRoot != nullptr )
        {
            pose._position = pRoot->getZeroOriginPosition();
            pose._rotation = pRoot->getLocalRotation();
            pose._scale    = pRoot->getLocalScale();
        }
        outFrame.resize( Internal::kHeaderByteCount );
        if ( bWithProperties && writeProperties( outFrame ) == false )
            return false;
        const uint32 propertyByteCount = static_cast<uint32>( outFrame.size() - Internal::kHeaderByteCount );
        Memory::copy( outFrame.data(), &pose, sizeof( pose ) );
        Memory::copy( outFrame.data() + sizeof( pose ), &propertyByteCount, sizeof( propertyByteCount ) );
        vector<uint8> state;
        if ( ComponentStateCodec::captureObject( _object, state, nullptr ) == false )
            return false;
        outFrame.insert( outFrame.end(), state.begin(), state.end() );
        return true;
    }

    bool RewindFrameCodec::writeProperties( vector<uint8>& outBytes ) const
    {
        vector<uint8> bytes;
        for ( Component* const pComponent : _object.getComponents() )
        {
            // 시계를 되돌리면 되감기가 멈추고, 기록하는 쪽 자신의 상태는 코덱이 싣는다. 파생 컴포넌트는 붙인 쪽이 다시 세운다
            const bool bSkipped = pComponent == nullptr || pComponent == &_recorder || pComponent->isPendingDestroy() || pComponent->isTransient() ||
                                  TypeCastUtil::castTo<TimeClockComponent>( pComponent ) != nullptr;
            if ( bSkipped )
                continue;
            if ( RewindFrameCodecInternal::writeProperties( *pComponent, bytes ) == false )
                return false; // 까닭은 직렬화기가 남겼다
            const RewindFrameCodecInternal::PropertyEntry entry{ pComponent->getComponentID(), bytes.size() };
            const uint8* const                            pEntry = reinterpret_cast<const uint8*>( &entry );
            outBytes.insert( outBytes.end(), pEntry, pEntry + sizeof( entry ) );
            outBytes.insert( outBytes.end(), bytes.begin(), bytes.end() );
        }
        return true;
    }

    void RewindFrameCodec::readProperties( const uint8* pData, size_t size ) const
    {
        using Internal = RewindFrameCodecInternal;
        vector<uint8>                   current;
        vector<Internal::PropertyBytes> listBefore;
        vector<Internal::PropertyBytes> listAfter;
        size_t                          offset = 0;
        while ( offset + sizeof( Internal::PropertyEntry ) <= size )
        {
            Internal::PropertyEntry entry{};
            Memory::copy( &entry, pData + offset, sizeof( entry ) );
            offset += sizeof( entry );
            const uint8* const pBytes    = pData + offset;
            const size_t       byteCount = static_cast<size_t>( entry._byteCount );
            offset += byteCount;
            Component* pTarget = nullptr;
            _object.forEachComponent( [&]( Component* pComponent )
            {
                if ( pComponent->getComponentID() == entry._componentID )
                    pTarget = pComponent;
            } );
            if ( pTarget == nullptr || Internal::writeProperties( *pTarget, current ) == false )
                continue;
            if ( current.size() == byteCount && Memory::compare( current.data(), pBytes, byteCount ) == 0 )
                continue;
            const bool bWasActive = pTarget->isActiveSelf();
            Internal::writeEachProperty( *pTarget, listBefore );
            if ( BinarySerializer::deserialize( pTarget, *pTarget->getTypeInfo(), pBytes, byteCount, SerializeReadParams{},
                                                SerializeContext::getDefault( SerializePurpose::Snapshot ) )
                     .isRead() == false )
                continue; // 까닭은 직렬화기가 남겼다
            const bool bActive = pTarget->isActiveSelf();
            if ( bActive != bWasActive )
            {
                pTarget->setActive( bWasActive ); // 값만 쓰면 켜고 끄는 알림이 빠진다
                pTarget->setActive( bActive );
            }
            // 되감기 걸음마다 지나는 길이라 `notifyStateWritten`(모든 칸 + `onPostLoad`)을 부르지 않는다
            Internal::writeEachProperty( *pTarget, listAfter );
            for ( size_t index = 0; index < listAfter.size() && index < listBefore.size(); ++index )
            {
                if ( listAfter[index]._bytes != listBefore[index]._bytes )
                    pTarget->onPropertyChanged( PropertyName::fromData( listAfter[index]._name ) );
            }
        }
    }

    void RewindFrameCodec::read( const vector<uint8>& frame ) const
    {
        using Internal = RewindFrameCodecInternal;
        Internal::RootPose pose{};
        uint32             propertyByteCount = 0;
        if ( frame.size() < Internal::kHeaderByteCount )
            return;
        Memory::copy( &pose, frame.data(), sizeof( pose ) );
        Memory::copy( &propertyByteCount, frame.data() + sizeof( pose ), sizeof( propertyByteCount ) );
        // 코덱 상태보다 먼저 쓴다 — 코덱을 읽은 뒤의 `onStateApplied` 가 되돌린 설정 위에서 다시 세운다
        readProperties( frame.data() + Internal::kHeaderByteCount, propertyByteCount );
        const vector<uint8> state( frame.begin() + static_cast<ptrdiff_t>( Internal::kHeaderByteCount + propertyByteCount ), frame.end() );
        vector<uint8>       current;
        if ( state.empty() == false && ComponentStateCodec::captureObject( _object, current, nullptr ) )
            ComponentStateCodec::restoreChangedEntries( _object, state, current, nullptr );
        SceneComponent* const pRoot = _object.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        pRoot->setZeroOriginPosition( pose._position );
        pRoot->setLocalRotation( pose._rotation );
        pRoot->setLocalScale( pose._scale );
    }
} // namespace sw
