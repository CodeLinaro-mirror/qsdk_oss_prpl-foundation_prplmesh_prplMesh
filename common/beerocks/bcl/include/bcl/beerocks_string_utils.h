/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BEEROCKS_STRING_UTILS_H_
#define _BEEROCKS_STRING_UTILS_H_

#include <stdint.h>
#include <string.h>

#include <cstddef>
#include <string>
#include <vector>

namespace beerocks {
class string_utils {
public:
    ///
    /// @brief trim whitespace in place from the head of a string.
    ///
    /// @param[in,out] str String to trim.
    /// @param[in] additional_chars Extra characters to trim besides whitespace.
    ///
    static void ltrim(std::string &, const std::string &additional_chars = std::string());

    ///
    /// @brief trim whitespace in place from the tail of a string.
    ///
    /// @param[in,out] str String to trim.
    /// @param[in] additional_chars Extra characters to trim besides whitespace.
    ///
    static void rtrim(std::string &, const std::string &additional_chars = std::string());

    ///
    /// @brief trim whitespace in place from the head and tail of a string.
    ///
    /// @param[in,out] str String to trim.
    /// @param[in] additional_chars Extra characters to trim besides whitespace.
    ///
    static void trim(std::string &, const std::string &additional_chars = std::string());

    ///
    /// @brief get a head trimmed substring from provided string
    ///
    /// @return string the resulting trimmed substring
    ///
    static std::string ltrimmed_substr(const std::string &);

    ///
    /// @brief get a tail trimmed substring from provided string
    ///
    /// @return string the resulting trimmed substring
    ///
    static std::string rtrimmed_substr(const std::string &);

    ///
    /// @brief get a head and tail trimmed substring from provided string
    ///
    /// @return string the resulting trimmed substring
    ///
    static std::string trimmed_substr(const std::string &);

    ///
    /// @brief check if the provided string is empty
    ///
    /// @return boolean true if the string contains only whitespace characters
    ///
    static bool is_empty(const std::string &);

    ///
    /// @brief convert a boolean to its string representation
    ///
    /// @param[in] val Boolean value.
    /// @return string representation of the boolean value ["true" | "false"]
    ///
    static std::string bool_str(bool val);

    /**
     * @brief Split a string on a delimiter character.
     *
     * @param[in] s String to split.
     * @param[in] delim Delimiter character.
     * @return The tokens between delimiters; empty tokens in the middle are kept, a trailing
     * empty token is not.
     */
    static std::vector<std::string> str_split(const std::string &s, char delim);

    /**
     * @brief Compare two strings for equality, ignoring ASCII case.
     *
     * @param[in] lstr First string.
     * @param[in] rstr Second string.
     * @return true if both strings have the same length and equal characters ignoring case.
     */
    static bool case_insensitive_compare(const std::string &, const std::string &);

    /**
     * @brief Check is string @a str ends with the string @a suffix.
     * 
     * @param str A string to check if it ends with @a suffix. 
     * @param suffix A suffix to check whether @a str ends with it.
     * @return true if @a str ends with @a suffix, false otherwise.
     */
    static bool endswith(const std::string &str, const std::string &suffix);

#ifndef __GNUC__
#define __builtin_FILE() __FILE__
#define __builtin_LINE() __LINE__
#endif

    /**
     * @brief Convert a decimal string to a 64-bit integer.
     *
     * Leading and trailing whitespace is ignored. An empty string, a string with characters
     * other than '-' and digits, or a failed conversion is logged as a warning (naming the
     * caller) and yields 0.
     *
     * @param[in] str String to convert.
     * @param[in] calling_file Source file of the caller, for the warning log (default: caller).
     * @param[in] calling_line Source line of the caller, for the warning log (default: caller).
     * @return The converted value, or 0 on failure.
     */
    static int64_t stoi(const std::string &str, const char *calling_file = __builtin_FILE(),
                        int calling_line = __builtin_LINE());

    /**
     * @brief Convert a hex represented string into characters.
     *
     * @param [in] hex_data Hexadecimal string
     * 
     * @return Container of type T (vector or string) where each cell contains a single character.
     */
    template <class T> static T hex_to_bytes(const std::string &hex_data)
    {
        T data;

        // Convert the input data from hex string to character
        // sequence and push into T type container
        size_t hex_data_len = hex_data.length();
        for (size_t i = 0; i < hex_data_len; i += 2) {
            auto byte     = hex_data.substr(i, 2);
            auto hex_byte = uint8_t(strtol(byte.c_str(), nullptr, 16));
            data.push_back(hex_byte);
        }

        return data;
    }

    /**
     * @brief Convert an integer to a lowercase hexadecimal string, left padded with zeroes.
     *
     * For example, (255, 4) gives "00ff" and (255, 1) gives "ff".
     *
     * @param[in] integer Value to convert.
     * @param[in] number_of_digits Minimum number of digits in the result.
     * @return Hexadecimal string.
     */
    static std::string int_to_hex_string(const unsigned int integer,
                                         const uint8_t number_of_digits);

    /**
     * @brief Convert a byte array to a hexadecimal string.
     *
     * @param [in] data Pointer to the byte array.
     * @param [in] length Number of bytes to convert.
     * @return std::string Hexadecimal representation of the input bytes.
     */
    static std::string bytes_to_hex_string(const uint8_t *data, size_t length);

    /**
     * @brief Check that a string contains only hexadecimal digits (0-9, a-f, A-F).
     *
     * An empty string passes; callers that need a non-empty or even-length value must
     * check that separately.
     *
     * @param [in] str String to check.
     * @return true if every character of @a str is a hexadecimal digit.
     */
    static bool has_only_hex_digits(const std::string &str);

    /**
     * @brief Convert bytes string to a string, e.g. "7072706c4d657368" -> "prplMesh".
     * 
     * @param [in] bytes_string Bytes string.
     * @return std::string Converted string.
     */
    static std::string bytes_string_to_string(const std::string &bytes_string);

    /**
     * @brief Decode a base64url string (RFC 4648 with URL-safe alphabet).
     *
     * Padding is optional.
     *
     * @param [in] input base64url string.
     * @param [out] output Decoded bytes; cleared on failure.
     * @return true on success, false if @a input has a character outside the alphabet.
     */
    static bool base64_url_decode(const std::string &input, std::string &output);

    /**
     * @brief Copy a C string into a fixed-size buffer, always null terminating it.
     *
     * If @a src does not fit, it is truncated and an error is logged.
     *
     * @param[out] dst Destination buffer.
     * @param[in] src Null-terminated source string.
     * @param[in] dst_len Size of @a dst in bytes.
     */
    static void copy_string(char *dst, const char *src, size_t dst_len);
};
} // namespace beerocks

#endif //_BEEROCKS_STRING_UTILS_H_
