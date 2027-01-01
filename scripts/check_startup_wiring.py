#!/usr/bin/env python3
"""Check production wiring outside the startup and profile behavior fixtures."""

import argparse
import re
from pathlib import Path


def source(path):
    code = re.sub(r"//[^\n]*|/\*.*?\*/", "", path.read_text(encoding="utf-8"), flags=re.S)
    return re.sub(r"\s+", "", code)


def ordered(code, *fragments):
    offset = 0
    for fragment in fragments:
        index = code.find(fragment, offset)
        if index < 0:
            raise SystemExit(f"Missing or out-of-order startup binding: {fragment}")
        offset = index + len(fragment)


def application(root):
    code = source(root / "src/main.cpp")
    for call in ("application_startup::execute(", "application_result_recovery::execute(",
                 "runReadyApplication(context)", "runReadyApplicationAfterResultRecovery(context)"):
        if code.count(call) != 1:
            raise SystemExit(f"Expected a single startup path through {call}")
    ordered(code, "intrun(){", "returnapplication_startup::execute(context.profileReady(),",
            ".initializeDatabases=", "initializeApplicationDatabases(context.chartRepository,"
            "context.scoreRepository,context.replayRepository,context.musicPlaylistRepository)",
            ".reportFatal=", "reportStartupFailure(context,result)",
            ".recoverStorage=", "recoverStorageWithProgress(context)",
            ".quitRequested=", "context.quitFlag.load()",
            ".reconcileReplayFiles=", "reconcileProfileReplayFiles(context.replayRepository,",
            ".runReadyApplication=", "runReadyApplication(context)")
    ordered(code, "voidrunReadyApplication(ApplicationContext&context){",
            "application_result_recovery::execute(", ".recover=", "context.recoverPendingResults()",
            ".reportWarning=", "reportResultRecoveryWarning(recovery)",
            ".startProfileServices=", "context.startIrServices()",
            ".runReadyRuntime=", "runReadyApplicationAfterResultRecovery(context)")


def profile(root):
    code = source(root / "src/PlayerProfileManager.cpp")
    # Unsafe inspection must keep the destination and its backup available.
    ordered(code, "caseProfileUse::RecoverOverwrite:",
            "return{.deep=true,.allowSupportedOlderDatabases=true,.unsafeFileError=ProfileError::IoFailure};")
    ordered(code, "destinationValidation=validateProfileFiles(applicationRoot,destination,id,"
            "ProfileUse::RecoverOverwrite);", "if(destinationValidation.ok())",
            "removeTree(entry.path(),errorMessage)",
            "if(destinationValidation.error!=ProfileError::IntegrityFailure){", "returnfalse;",
            "backupValidation=validateProfileFiles(applicationRoot,backup,id,ProfileUse::Manage);",
            "if(!backupValidation.ok()){", "returnfalse;",
            "removeTree(destination.root,errorMessage)",
            "durableRename(backup.root,destination.root,errorMessage)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("area", choices=("application", "profile"))
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    (application if args.area == "application" else profile)(args.root)
    print(f"{args.area} startup wiring audit passed")
