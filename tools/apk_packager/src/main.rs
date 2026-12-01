use apk::build::ApkBuilder;
use apk::sign::{Signer, SigningIdentity};
use apk::{Abi, ApiLevel, LibraryName, PackageName, VersionCode};
use std::env;
use std::error::Error;
use std::path::Path;

fn run() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = env::args().collect();
    if args.len() != 5 {
        return Err(
            "usage: master-ludo-apk-packager <arm64-so> <armv7-so> <signing-pem> <output-apk>"
                .into(),
        );
    }

    let identity = SigningIdentity::from_pem_file(&args[3])?;
    let mut builder = ApkBuilder::native_activity(
        PackageName::try_new("com.akaswising.masterludo")?,
        LibraryName::try_new("masterludo")?,
    );

    builder
        .label("Master Ludo")
        .version(VersionCode::try_from(2u32)?, "0.2.0")
        .min_sdk(ApiLevel::LOLLIPOP)
        .target_sdk(ApiLevel::try_from(35u32)?)
        .debuggable(false);

    builder.native_library(Abi::Arm64V8a, Path::new(&args[1]))?;
    builder.native_library(Abi::ArmeabiV7a, Path::new(&args[2]))?;
    builder.sign_with(Signer::new(identity)?);
    builder.write(Path::new(&args[4]))?;

    println!("Created signed native APK: {}", args[4]);
    Ok(())
}

fn main() {
    if let Err(error) = run() {
        eprintln!("APK packaging failed: {error}");
        std::process::exit(1);
    }
}
