// Rendert eine HTML- oder SVG-Datei mit WebKit als PNG: bild.swift ein aus breite
import AppKit
import WebKit
let a = CommandLine.arguments
let width = Double(a[3]) ?? 390
final class R: NSObject, WKNavigationDelegate {
    func webView(_ w: WKWebView, didFinish n: WKNavigation!) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) {
            w.evaluateJavaScript("Math.ceil(document.body ? document.body.getBoundingClientRect().height + (document.querySelector('main') ? 24 : 0) : document.documentElement.getBoundingClientRect().height)") { h, _ in
                w.setFrameSize(NSSize(width: width, height: (h as? Double) ?? 800))
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) {
                    w.takeSnapshot(with: nil) { img, _ in
                        guard let t = img?.tiffRepresentation, let png = NSBitmapImageRep(data: t)?.representation(using: .png, properties: [:]) else { exit(1) }
                        try! png.write(to: URL(fileURLWithPath: a[2]))
                        exit(0)
                    }
                }
            }
        }
    }
}
_ = NSApplication.shared
let web = WKWebView(frame: NSRect(x: 0, y: 0, width: width, height: 200))
let r = R()
web.navigationDelegate = r
let url = URL(fileURLWithPath: a[1])
if url.pathExtension == "svg" {   // SVG auf die volle Breite ziehen
    let svg = (try! String(contentsOf: url, encoding: .utf8)).replacingOccurrences(of: "width=\"90mm\" height=\"55mm\"", with: "width=\"100%\"")
    web.loadHTMLString("<body style=\"margin:0\">" + svg + "</body>", baseURL: nil)
} else {
    web.loadFileURL(url, allowingReadAccessTo: url.deletingLastPathComponent())
}
DispatchQueue.main.asyncAfter(deadline: .now() + 30) { exit(2) }
RunLoop.main.run()
