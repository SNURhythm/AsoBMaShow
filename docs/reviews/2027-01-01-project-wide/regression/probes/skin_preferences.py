"""Reuse the skin validator and package store test objects with synthetic profiles."""
from pathlib import Path
from review_probe import run_probe


objects = ["AtomicFile", "VersionedJson", "skin/SkinCommitCoordinator",
           "skin/package/SkinPackageStore", "skin/package/SkinArchiveImporter",
           "skin/package/SkinPackageOperationService", "skin/package/SkinPackageCatalog"]
run_probe("gameplay_skin_validator_tests", "tests/gameplay_skin_validator_tests.cpp",
          Path(__file__).with_suffix(".cpp").read_text(),
          other_objects=[f"CMakeFiles/skin_package_store_tests.dir/src/{name}.cpp.o"
                         for name in objects])
