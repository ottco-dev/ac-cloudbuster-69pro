// Liest QR-Codes aus Bildern mit macOS-Bordmitteln (CoreImage) zur Kontrolle.
import AppKit
import CoreImage
let d = CIDetector(ofType: CIDetectorTypeQRCode, context: nil, options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])!
for p in CommandLine.arguments.dropFirst() {
    guard let img = CIImage(contentsOf: URL(fileURLWithPath: p)) else { print("?"); continue }
    print(d.features(in: img).compactMap { ($0 as? CIQRCodeFeature)?.messageString }.sorted().joined(separator: "\u{1f}"))
}
