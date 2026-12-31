public struct DeviceID: Equatable {
    public let vendor: UInt16
    public let product: UInt16

    public init(vendor: UInt16, product: UInt16) {
        self.vendor = vendor
        self.product = product
    }

    /// Parses "vid:pid" in hex.
    public init?(_ text: String) {
        let fields = text.split(separator: ":", omittingEmptySubsequences: false)
        guard fields.count == 2,
              let vendor = UInt16(fields[0], radix: 16),
              let product = UInt16(fields[1], radix: 16) else { return nil }
        self.init(vendor: vendor, product: product)
    }
}
