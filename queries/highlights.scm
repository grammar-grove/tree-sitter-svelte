(tag_name) @tag
(erroneous_end_tag_name) @tag.error
(doctype) @constant
(processing_instruction) @constant
(cdata) @string
(comment) @comment
(entity) @string.escape

(attribute_name) @attribute
(attribute_value) @string
(snippet_name) @function
(snippet_type_parameters) @type

[
  (block_start_tag)
  (block_tag)
  (block_end_tag)
  (expression_tag)
] @keyword

(each_start
  "as" @keyword)

[
  "<"
  ">"
  "</"
  "/>"
  "{"
  "}"
] @punctuation.bracket
