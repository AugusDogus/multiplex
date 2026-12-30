import Foundation

/// Reads what a server sent so that one odd entry costs no more than itself. A detail that makes no
/// sense reads as missing, or else the smallest thing around it that can go does: a list keeps the
/// entries that can be read. Every answer goes through here, so no list needs a way of its own.
enum Lenient {
    /// Strict first, which is all that nearly every answer needs. What is not such an answer at all fails as it does there.
    static func decode<T: Decodable>(_ type: T.Type, from data: Data) throws -> T {
        let decoder = JSONDecoder()
        do {
            return try decoder.decode(type, from: data)
        } catch {
            guard let sifted = try? decoder.decode(Sifted<T>.self, from: data) else { throw error }
            return sifted.value
        }
    }

    private struct Sifted<T: Decodable>: Decodable {
        let value: T

        init(from decoder: Decoder) throws { value = try Sieve.read(T.self, from: decoder) }
    }
}

extension Double {
    /// Without its fraction. A server may send any number, and converting one too large for a whole number would end the app.
    public var whole: Int { isNaN ? 0 : Int(Swift.min(Swift.max(self, -9e15), 9e15)) }
}

/// The list an answer is about. An answer with something else in its place is an error and never
/// looks like an empty list.
struct Listing<Element: Decodable>: Decodable {
    /// One for each entry of the list, in its place; `nil` for one that cannot be read.
    let rows: [Element?]

    var elements: [Element] { rows.compactMap { $0 } }

    init(from decoder: Decoder) throws {
        rows = if let sieve = decoder as? Sieve { try Sieve.rows(Element.self, from: sieve.base) } else { try [Element](from: decoder) }
    }
}

extension KeyedDecodingContainer {
    /// `nil` only when the answer leaves the list out, as Plex does with one that is empty.
    func decodeIfPresent<Element>(_ type: Listing<Element>.Type, forKey key: Key) throws -> Listing<Element>? {
        contains(key) ? try decode(type, forKey: key) : nil
    }
}

/// `base`, except that optional fields and entries of lists that cannot be read are left out.
private struct Sieve: Decoder {
    let base: any Decoder
    /// Whether this reads an entry of a list. One without a single known field is not of its kind.
    var isEntry = false

    var codingPath: [any CodingKey] { base.codingPath }
    var userInfo: [CodingUserInfoKey: Any] { base.userInfo }

    static func read<T: Decodable>(_ type: T.Type, from base: any Decoder, isEntry: Bool = false) throws -> T {
        if let list = type as? any Siftable.Type, let sifted = try list.init(sifting: base) as? T { return sifted }
        return try T(from: Sieve(base: base, isEntry: isEntry))
    }

    static func rows<Element: Decodable>(_ type: Element.Type, from base: any Decoder) throws -> [Element?] {
        var entries = try base.unkeyedContainer()
        var rows: [Element?] = []
        while !entries.isAtEnd {
            let entry = try entries.superDecoder()
            rows.append(try? read(type, from: entry, isEntry: true))
        }
        return rows
    }

    func container<Key: CodingKey>(keyedBy type: Key.Type) throws -> KeyedDecodingContainer<Key> {
        let fields = try base.container(keyedBy: type)
        if isEntry, fields.allKeys.isEmpty {
            throw DecodingError.dataCorrupted(.init(codingPath: codingPath, debugDescription: "None of its fields are known"))
        }
        return KeyedDecodingContainer(Fields(base: fields))
    }

    func unkeyedContainer() throws -> any UnkeyedDecodingContainer { try base.unkeyedContainer() }

    func singleValueContainer() throws -> any SingleValueDecodingContainer {
        Value(base: try base.singleValueContainer(), decoder: base)
    }

    private struct Value: SingleValueDecodingContainer {
        let base: any SingleValueDecodingContainer
        let decoder: any Decoder

        var codingPath: [any CodingKey] { base.codingPath }
        func decodeNil() -> Bool { base.decodeNil() }
        func decode(_ type: Bool.Type) throws -> Bool { try base.decode(type) }
        func decode(_ type: String.Type) throws -> String { try base.decode(type) }
        func decode(_ type: Double.Type) throws -> Double { try base.decode(type) }
        func decode(_ type: Float.Type) throws -> Float { try base.decode(type) }
        func decode(_ type: Int.Type) throws -> Int { try base.decode(type) }
        func decode(_ type: Int8.Type) throws -> Int8 { try base.decode(type) }
        func decode(_ type: Int16.Type) throws -> Int16 { try base.decode(type) }
        func decode(_ type: Int32.Type) throws -> Int32 { try base.decode(type) }
        func decode(_ type: Int64.Type) throws -> Int64 { try base.decode(type) }
        func decode(_ type: UInt.Type) throws -> UInt { try base.decode(type) }
        func decode(_ type: UInt8.Type) throws -> UInt8 { try base.decode(type) }
        func decode(_ type: UInt16.Type) throws -> UInt16 { try base.decode(type) }
        func decode(_ type: UInt32.Type) throws -> UInt32 { try base.decode(type) }
        func decode(_ type: UInt64.Type) throws -> UInt64 { try base.decode(type) }
        func decode<T: Decodable>(_ type: T.Type) throws -> T { try read(type, from: decoder) }
    }

    private struct Fields<Key: CodingKey>: KeyedDecodingContainerProtocol {
        let base: KeyedDecodingContainer<Key>

        var codingPath: [any CodingKey] { base.codingPath }
        var allKeys: [Key] { base.allKeys }
        func contains(_ key: Key) -> Bool { base.contains(key) }
        func decodeNil(forKey key: Key) throws -> Bool { try base.decodeNil(forKey: key) }

        func decode<T: Decodable>(_ type: T.Type, forKey key: Key) throws -> T {
            guard contains(key) else { return try base.decode(type, forKey: key) }
            return try read(type, from: base.superDecoder(forKey: key))
        }

        func decodeIfPresent<T: Decodable>(_ type: T.Type, forKey key: Key) throws -> T? {
            contains(key) ? try? decode(type, forKey: key) : nil
        }

        // Plain types have a way of their own, which would fail for an odd detail.
        func decodeIfPresent(_ type: Bool.Type, forKey key: Key) throws -> Bool? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: String.Type, forKey key: Key) throws -> String? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Double.Type, forKey key: Key) throws -> Double? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Float.Type, forKey key: Key) throws -> Float? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Int.Type, forKey key: Key) throws -> Int? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Int8.Type, forKey key: Key) throws -> Int8? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Int16.Type, forKey key: Key) throws -> Int16? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Int32.Type, forKey key: Key) throws -> Int32? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: Int64.Type, forKey key: Key) throws -> Int64? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: UInt.Type, forKey key: Key) throws -> UInt? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: UInt8.Type, forKey key: Key) throws -> UInt8? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: UInt16.Type, forKey key: Key) throws -> UInt16? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: UInt32.Type, forKey key: Key) throws -> UInt32? { try? base.decodeIfPresent(type, forKey: key) }
        func decodeIfPresent(_ type: UInt64.Type, forKey key: Key) throws -> UInt64? { try? base.decodeIfPresent(type, forKey: key) }

        func nestedContainer<Nested: CodingKey>(keyedBy type: Nested.Type, forKey key: Key) throws -> KeyedDecodingContainer<Nested> {
            try superDecoder(forKey: key).container(keyedBy: type)
        }

        func nestedUnkeyedContainer(forKey key: Key) throws -> any UnkeyedDecodingContainer { try base.nestedUnkeyedContainer(forKey: key) }
        func superDecoder() throws -> any Decoder { Sieve(base: try base.superDecoder()) }
        func superDecoder(forKey key: Key) throws -> any Decoder { Sieve(base: try base.superDecoder(forKey: key)) }
    }
}

/// An array, whatever is in it.
private protocol Siftable {
    init(sifting base: any Decoder) throws
}

extension Array: Siftable where Element: Decodable {
    init(sifting base: any Decoder) throws { self = try Sieve.rows(Element.self, from: base).compactMap { $0 } }
}
