import SwiftUI

// MARK: - Value formatting

/// Turns parameter values into the short strings shown inside the knobs.
enum AIVFormat {
    static func decibels(_ v: Double) -> String {
        if abs(v) < 0.05 { return "0.0 dB" }
        return String(format: "%+.1f dB", v)
    }
    static func hertz(_ v: Double) -> String {
        if v >= 10000 { return String(format: "%.1f kHz", v / 1000) }
        if v >= 1000 { return String(format: "%.2f kHz", v / 1000) }
        return String(format: "%.0f Hz", v)
    }
    static func milliseconds(_ v: Double) -> String {
        if v < 1 { return String(format: "%.2f ms", v) }
        if v < 10 { return String(format: "%.1f ms", v) }
        if v >= 1000 { return String(format: "%.2f s", v / 1000) }
        return String(format: "%.0f ms", v)
    }
    static func seconds(_ v: Double) -> String { milliseconds(v * 1000) }
    static func percent(_ v: Double) -> String { String(format: "%.0f %%", v) }
    static func ratio(_ v: Double) -> String { String(format: "%.1f:1", v) }
    static func q(_ v: Double) -> String { String(format: "Q %.2f", v) }
    /// 0...100 % spans one octave down to one octave up, 50 % is no shift.
    static func semitones(_ v: Double) -> String {
        let st = (v - 50) / 50 * 12
        if abs(st) < 0.05 { return "0.0 st" }
        return String(format: "%+.1f st", st)
    }
    /// Linear gain 0...1 shown in dB.
    static func gain(_ v: Double) -> String {
        if v <= 0.0001 { return "-inf dB" }
        return decibels(20 * log10(v))
    }
    static func highCut(_ v: Double) -> String { v >= 19900 ? "Off" : hertz(v) }
}

/// How a knob's travel maps onto its range.
enum KnobTaper {
    case linear
    /// Equal travel per octave: for frequencies and times.
    case logarithmic
}

struct ArcKnob: View {
    @Binding var value: Double
    var range: ClosedRange<Double>
    var title: String
    var unit: String
    var size: CGFloat
    var trackWidth: CGFloat
    var taper: KnobTaper
    var defaultValue: Double?
    var accent: Color
    var format: ((Double) -> String)?

    @State private var dragStart: Double = 0
    @State private var isDragging: Bool = false

    init(value: Binding<Double>,
         range: ClosedRange<Double>,
         title: String,
         unit: String = "",
         size: CGFloat = 60,
         trackWidth: CGFloat = 4,
         taper: KnobTaper = .linear,
         defaultValue: Double? = nil,
         accent: Color = .cyan,
         format: ((Double) -> String)? = nil) {
        self._value = value
        self.range = range
        self.title = title
        self.unit = unit
        self.size = size
        self.trackWidth = trackWidth
        self.taper = taper
        self.defaultValue = defaultValue
        self.accent = accent
        self.format = format
    }

    private var usesLog: Bool {
        taper == .logarithmic && range.lowerBound > 0
    }

    /// Position of the knob, 0...1.
    var normalizedValue: Double {
        let v = Swift.min(Swift.max(value, range.lowerBound), range.upperBound)
        let span = range.upperBound - range.lowerBound
        guard span > 0 else { return 0 }
        if usesLog {
            return log(v / range.lowerBound) / log(range.upperBound / range.lowerBound)
        }
        return (v - range.lowerBound) / span
    }

    private func denormalized(_ n: Double) -> Double {
        let t = Swift.min(Swift.max(n, 0), 1)
        if usesLog {
            return range.lowerBound * pow(range.upperBound / range.lowerBound, t)
        }
        return range.lowerBound + t * (range.upperBound - range.lowerBound)
    }

    private var valueText: String {
        if let format = format { return format(value) }
        return String(format: "%.1f", value) + unit
    }

    var body: some View {
        VStack(spacing: 6) {
            ZStack {
                // Background track
                Circle()
                    .trim(from: 0.15, to: 0.85)
                    .stroke(Color.black.opacity(0.45), style: StrokeStyle(lineWidth: trackWidth, lineCap: .round))
                    .rotationEffect(.degrees(90))
                    .frame(width: size, height: size)

                // Active track
                Circle()
                    .trim(from: 0.15, to: 0.15 + (0.7 * normalizedValue))
                    .stroke(
                        LinearGradient(gradient: Gradient(colors: [accent.opacity(0.7), accent]), startPoint: .leading, endPoint: .trailing),
                        style: StrokeStyle(lineWidth: trackWidth, lineCap: .round)
                    )
                    .rotationEffect(.degrees(90))
                    .frame(width: size, height: size)
                    .shadow(color: accent.opacity(isDragging ? 0.9 : 0.5), radius: isDragging ? 6 : 3, x: 0, y: 0)

                Text(valueText)
                    .font(.system(size: size < 56 ? 8.5 : 9.5, weight: .bold, design: .monospaced))
                    .foregroundColor(.white)
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
                    .frame(width: size - 2 * trackWidth - 6)
            }
            .contentShape(Circle())
            // Double-click returns the control to its default.
            .onTapGesture(count: 2) {
                if let defaultValue = defaultValue {
                    value = defaultValue
                }
            }
            .gesture(
                DragGesture(minimumDistance: 1)
                    .onChanged { gesture in
                        if !isDragging {
                            isDragging = true
                            dragStart = normalizedValue
                        }
                        // 200 points of travel cover the whole range.
                        let delta = Double(-gesture.translation.height) / 200.0
                        value = denormalized(dragStart + delta)
                    }
                    .onEnded { _ in
                        isDragging = false
                    }
            )

            Text(title)
                .font(.system(size: 9, weight: .semibold))
                .foregroundColor(.gray)
                .multilineTextAlignment(.center)
                .lineLimit(1)
                .frame(width: size + 10)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(title))
        .accessibilityValue(Text(valueText))
        .accessibilityAdjustableAction { direction in
            let step = direction == .increment ? 0.02 : -0.02
            value = denormalized(normalizedValue + step)
        }
    }
}

// MARK: - Meters

/// Horizontal gain-reduction meter: fills from the left as reduction grows.
struct ReductionMeter: View {
    /// Reduction in dB; the sign is ignored.
    var reduction: Double
    /// Reduction that fills the whole bar.
    var fullScale: Double = 20
    var label: String = "GR"
    var color: Color = .orange

    var body: some View {
        let amount = abs(reduction)
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 8, weight: .bold))
                .foregroundColor(.gray)
                .frame(width: 34, alignment: .leading)
            GeometryReader { geometry in
                ZStack(alignment: .leading) {
                    Capsule().fill(Color.black.opacity(0.45))
                    Capsule()
                        .fill(color)
                        .frame(width: geometry.size.width * CGFloat(Swift.min(amount / fullScale, 1)))
                }
            }
            .frame(height: 4)
            Text(amount < 0.05 ? "0.0" : String(format: "-%.1f", amount))
                .font(.system(size: 8, weight: .medium, design: .monospaced))
                .foregroundColor(.white.opacity(0.75))
                .frame(width: 30, alignment: .trailing)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(label))
        .accessibilityValue(Text(String(format: "%.1f decibels", -amount)))
    }
}

/// Peak level meter, -60...0 dBFS, turning red at the top.
struct LevelMeter: View {
    var levelDb: Double
    var label: String

    var body: some View {
        let t = Swift.min(Swift.max((levelDb + 60) / 60, 0), 1)
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 8, weight: .bold))
                .foregroundColor(.gray)
                .frame(width: 22, alignment: .leading)
            GeometryReader { geometry in
                ZStack(alignment: .leading) {
                    Capsule().fill(Color.black.opacity(0.45))
                    Capsule()
                        .fill(levelDb > -1 ? Color.red : (levelDb > -9 ? Color.yellow : Color.green))
                        .frame(width: geometry.size.width * CGFloat(t))
                }
            }
            .frame(height: 4)
            Text(levelDb <= -60 ? "-inf" : String(format: "%.1f", levelDb))
                .font(.system(size: 8, weight: .medium, design: .monospaced))
                .foregroundColor(.white.opacity(0.75))
                .frame(width: 30, alignment: .trailing)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(label))
        .accessibilityValue(Text(String(format: "%.1f dBFS", levelDb)))
    }
}

/// Small pill that lights up while the smart assist is correcting something.
struct SmartBadge: View {
    var text: String
    /// Correction in dB; the badge is dim when this is (almost) zero.
    var amount: Double

    var body: some View {
        let active = abs(amount) > 0.2
        Text(active ? "\(text) \(String(format: "%.1f", abs(amount))) dB" : text)
            .font(.system(size: 8, weight: .bold))
            .foregroundColor(active ? .black : .gray)
            .padding(.horizontal, 6)
            .padding(.vertical, 2)
            .background(Capsule().fill(active ? Color.yellow.opacity(0.9) : Color.white.opacity(0.08)))
    }
}

/// Lays knobs out in rows that wrap to the available width.
struct KnobGrid<Content: View>: View {
    var minimum: CGFloat = 72
    var content: Content

    init(minimum: CGFloat = 72, @ViewBuilder content: () -> Content) {
        self.minimum = minimum
        self.content = content()
    }

    var body: some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: minimum), spacing: 8)], alignment: .leading, spacing: 10) {
            content
        }
    }
}

// Styles the look of a Rack Unit
struct RackPanel<Content: View>: View {
    var title: String
    var isEnabled: Binding<Bool>? = nil
    var content: Content
    
    init(title: String, isEnabled: Binding<Bool>? = nil, @ViewBuilder content: () -> Content) {
        self.title = title
        self.isEnabled = isEnabled
        self.content = content()
    }
    
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            // Header
            HStack {
                Text(title.uppercased())
                    .font(.system(size: 11, weight: .bold))
                    .foregroundColor(.white.opacity(0.9))
                    .tracking(1.5)
                Spacer()
                
                if let isEnabled = isEnabled {
                    Toggle("", isOn: isEnabled)
                        .labelsHidden()
                        .toggleStyle(SwitchToggleStyle(tint: .cyan))
                        .scaleEffect(0.7)
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(Color.white.opacity(0.05))
            
            // Content
            content
                .padding(12)
                .opacity((isEnabled?.wrappedValue ?? true) ? 1.0 : 0.4)
                .disabled(!(isEnabled?.wrappedValue ?? true))
        }
        .background(Color(red: 0.1, green: 0.1, blue: 0.12))
        .cornerRadius(6)
        .overlay(
            RoundedRectangle(cornerRadius: 6)
                .stroke(Color.white.opacity(0.1), lineWidth: 1)
        )
    }
}

struct ModernSlider: View {
    @Binding var value: Double
    var range: ClosedRange<Double>
    var title: String
    
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(title)
                    .font(.caption)
                    .foregroundColor(.gray)
                Spacer()
                Text(String(format: "%.1f", value))
                    .font(.caption)
                    .foregroundColor(.white.opacity(0.8))
            }
            
            GeometryReader { geometry in
                ZStack(alignment: .leading) {
                    Rectangle()
                        .fill(Color.black.opacity(0.2))
                        .frame(height: 4)
                        .cornerRadius(2)
                    
                    Rectangle()
                        .fill(LinearGradient(gradient: Gradient(colors: [Color.blue, Color.cyan]), startPoint: .leading, endPoint: .trailing))
                        .frame(width: geometry.size.width * CGFloat((value - range.lowerBound) / (range.upperBound - range.lowerBound)), height: 4)
                        .cornerRadius(2)
                        .shadow(color: Color.cyan.opacity(0.5), radius: 2)
                }
            }
            .frame(height: 10)
    }
}
}

struct EffectGroup<Content: View>: View {
    var title: String
    var isEnabled: Binding<Bool>? = nil
    var content: Content
    
    init(title: String, isEnabled: Binding<Bool>? = nil, @ViewBuilder content: () -> Content) {
        self.title = title
        self.isEnabled = isEnabled
        self.content = content()
    }
    
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text(title)
                    .font(.system(size: 10, weight: .bold))
                    .foregroundColor(.cyan)
                    .tracking(1)
                
                Spacer()
                
                if let isEnabled = isEnabled {
                    Toggle("", isOn: isEnabled)
                        .labelsHidden()
                        .toggleStyle(SwitchToggleStyle(tint: .cyan))
                        .scaleEffect(0.8)
                }
            }
            
            VStack {
                content
            }
            .padding()
            .background(Color.black.opacity(0.3))
            .cornerRadius(8)
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(Color.white.opacity(0.1), lineWidth: 1)
            )
            .opacity((isEnabled?.wrappedValue ?? true) ? 1.0 : 0.4)
            .disabled(!(isEnabled?.wrappedValue ?? true))
        }
    }
}

