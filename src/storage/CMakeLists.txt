find_package(ZLIB REQUIRED)
target_sources(main PRIVATE
    AudioTranscoder.cpp
    BgaTranscoder.cpp
    ChartResourceInventory.cpp
    StorageApplicationIntegration.cpp
    StorageArchive.cpp
    StorageArchiveIO.cpp
    StorageArchiveMeasurement.cpp
    StorageArchivePreflight.cpp
    StorageArchiveTransaction.cpp
    StorageDirectoryEvidence.cpp
    StorageDirectoryInventory.cpp
    StorageDirectoryWorkingSet.cpp
    StorageFileTransaction.cpp
    StorageInventoryTask.cpp
    StorageMaintenanceGuard.cpp
    StorageMeasurement.cpp
    StorageMeasurementState.cpp
    StorageOptimizer.cpp
    StoragePathIndex.cpp
    StoragePlatform.cpp
    StoragePolicy.cpp
    StoragePreflight.cpp
    StorageScanScheduler.cpp
    StorageTask.cpp
    StorageVideoCapabilities.cpp
    StorageVideoEncoder.cpp
    StorageWorkScheduler.cpp
    VideoCompressionGeometry.cpp
)
target_link_libraries(main PRIVATE ZLIB::ZLIB)
