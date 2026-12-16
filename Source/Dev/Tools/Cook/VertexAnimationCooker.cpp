#include "pch.h"

#include "Dev/Tools/Cook/VertexAnimationCooker.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/VertexAnimationCookList.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Scene/MeshVertexAnimationBaker.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/MeshVertexAnimation.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    bool VertexAnimationCooker::cookClip( const VertexAnimationCookList& list, const hashed_string& clipName, const AbsolutePath& outputPath, float32 framesPerSecond )
    {
        MeshAssetData meshData;
        Skeleton      skeleton;
        if ( MeshAssetFormat::loadFromAsset( list._meshPath.id(), meshData ) == false )
        {
            SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookCould", "Vertex animation cook: could not read mesh '%#'", list._meshPath.c_str() );
            return false;
        }
        // 스켈레톤 · 클립은 쿠킹 작업의 입력으로 기록되도록 이 자리에서 읽는다(공유 캐시를 거치지 않는다 — `CookJob`).
        if ( skeleton.loadCopyFromAsset( list._skeletonPath.id() ) == false )
        {
            SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookCould2", "Vertex animation cook: could not read skeleton '%#'", list._skeletonPath.c_str() );
            return false;
        }
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        if ( mesh->setGeometry( std::move( meshData._listVertex ), std::move( meshData._listIndex ) ) == false )
            return false; // 읽기가 범위를 봤다 — 여기서 지면 메시가 오류를 남겼다
        if ( mesh->setSkin( std::move( meshData._listSkinVertex ), std::move( meshData._skinBinding ) ) == false )
            return false; // 메시가 까닭을 남겼다

        AnimationClip       clip;
        MeshVertexAnimation animation;
        const bool          bBaked =
            clip.loadCopyFromAsset( AssetID{ list.makeClipPath( clipName ) } ) && MeshVertexAnimationBaker::bake( *mesh, skeleton, clip, framesPerSecond, false, animation );
        if ( bBaked == false || animation.saveToFile( outputPath ) == false )
        {
            SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookFailed", "Vertex animation cook failed for '%#' clip '%#'", list._meshPath.c_str(), clipName.c_str() );
            return false;
        }
        return true;
    }

    uint32 VertexAnimationCooker::cookAll( const AbsolutePath& contentRoot, const AbsolutePath& cookedDir, float32 framesPerSecond, const CookCache& cookCache,
                                           uint32& outFailedCount )
    {
        const CookJobDesc    desc = CookJobDesc::make( CookerID::VertexAnimation, BitUtil::floatToBits( framesPerSecond ) ); // 설정 해시는 프레임율의 비트 그대로다
        const CookPassResult pass = cookCache.cookEachSource( CookPassDesc{ contentRoot, cookedDir, { VertexAnimationCookList::kExtension } }, [&]( const CookSourceFile& source, CookPassResult& inoutPass )
        {
            const string& relativePath = source.getAssetID();
            // 목록은 무엇을 구울지 정하려고 먼저 읽는다. 이 읽기는 기록하지 않는다 — 클립 작업마다 목록을 다시 읽어 그 작업의 입력으로 남긴다.
            VertexAnimationCookList list;
            bool                    bListLoaded = false;
            {
                const CookJob discovery( desc );
                bListLoaded = list.loadFromAsset( AssetID{ relativePath } );
            }
            if ( bListLoaded == false )
            {
                inoutPass.addFailure();
                return;
            }
            for ( const hashed_string& clipName : list._listClip )
            {
                const string outputID = MeshVertexAnimation::makeCookedPath( list._meshPath, clipName );
                if ( inoutPass.claimOutput( outputID, relativePath ) == false )
                    continue; // 같은 (메시, 클립)을 다른 목록 · 같은 목록의 다른 줄이 이미 굽는다
                const AbsolutePath outputPath = cookedDir.join( outputID );
                inoutPass.addOutput( cookCache.cookFile( desc, outputID, outputPath, [&]()
                {
                    VertexAnimationCookList jobList;
                    const bool              bCooked = jobList.loadFromAsset( AssetID{ relativePath } ) && cookClip( jobList, clipName, outputPath, framesPerSecond );
                    return bCooked ? CookOutputResult::Written : CookOutputResult::Failed;
                } ) );
            }
        } );
        outFailedCount += pass._failedCount;
        // 출력 루트가 빈 것은 같은 단계의 씬 쿠킹이 먼저 알린다(`SceneCooker.SceneCookNeedsOutput`).
        if ( pass._status == CookPassStatus::NoSourceRoot || pass._status == CookPassStatus::ListFailed )
            SW_LOG_ERROR_ID( "VertexAnimationCooker.VertexAnimationCookCould3", "Vertex animation cook could not list '%#' - nothing is cooked", contentRoot.str() );
        else if ( pass._status == CookPassStatus::Ran )
            SW_LOG_INFO_ID( "VertexAnimationCooker.VertexAnimationCookReused", "Vertex animation cook: %# reused from the DDC, %# cooked", pass._stats._reusedCount, pass._stats._cookedCount );
        return pass._stats.getWrittenCount();
    }
} // namespace sw
