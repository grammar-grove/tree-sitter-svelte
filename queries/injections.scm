; Later patterns win, so the defaults come first.
((script_element
  (raw_text) @injection.content)
  (#set! injection.language "javascript"))

((script_element
  (start_tag
    (attribute
      (attribute_name) @_name
      (quoted_attribute_value
        (attribute_value) @_value)))
  (raw_text) @injection.content)
  (#eq? @_name "lang")
  (#any-of? @_value "ts" "typescript")
  (#set! injection.language "typescript"))

((style_element
  (raw_text) @injection.content)
  (#set! injection.language "css"))

((style_element
  (start_tag
    (attribute
      (attribute_name) @_name
      (quoted_attribute_value
        (attribute_value) @_value)))
  (raw_text) @injection.content)
  (#eq? @_name "lang")
  (#any-of? @_value "scss" "sass" "less" "postcss" "stylus")
  (#set! injection.language "scss"))

((svelte_raw_text) @injection.content
  (#set! injection.language "javascript"))
