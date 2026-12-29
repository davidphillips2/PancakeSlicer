package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"math"
	"reflect"
	"strconv"
	"strings"
)

var jsonUnmarshaler = reflect.TypeFor[json.Unmarshaler]()

func decodeLoose(raw []byte, v any) error {
	dec := json.NewDecoder(bytes.NewReader(raw))
	dec.UseNumber()
	var tree any
	if err := dec.Decode(&tree); err != nil {
		return err
	}
	fitted := fitJSON(reflect.TypeOf(v).Elem(), tree)
	if fitted == nil && tree != nil {
		return errors.New("unexpected JSON shape")
	}
	body, err := json.Marshal(fitted)
	if err != nil {
		return err
	}
	return json.Unmarshal(body, v)
}

func fitJSON(t reflect.Type, v any) any {
	if v == nil || reflect.PointerTo(t).Implements(jsonUnmarshaler) {
		return v
	}
	switch t.Kind() {
	case reflect.Pointer:
		return fitJSON(t.Elem(), v)
	case reflect.Struct:
		object, ok := v.(map[string]any)
		if !ok {
			return nil
		}
		for i := range t.NumField() {
			field := t.Field(i)
			name, _, _ := strings.Cut(field.Tag.Get("json"), ",")
			if field.Anonymous && name == "" {
				fitJSON(field.Type, object)
				continue
			}
			name = cmpOr(name, field.Name)
			for key, value := range object {
				if strings.EqualFold(key, name) {
					object[key] = fitJSON(field.Type, value)
				}
			}
		}
		return object
	case reflect.Map:
		object, ok := v.(map[string]any)
		if !ok {
			return nil
		}
		for key, value := range object {
			object[key] = fitJSON(t.Elem(), value)
		}
		return object
	case reflect.Slice:
		list, ok := v.([]any)
		if !ok {
			return nil
		}
		kept := []any{}
		for _, value := range list {
			if value = fitJSON(t.Elem(), value); value != nil || t.Elem().Kind() == reflect.Pointer {
				kept = append(kept, value)
			}
		}
		return kept
	case reflect.Interface:
		return v
	}
	text, ok := scalarText(v)
	if !ok {
		return nil
	}
	switch t.Kind() {
	case reflect.String:
		return text
	case reflect.Bool:
		if b, err := strconv.ParseBool(strings.ToLower(text)); err == nil {
			return b
		}
	case reflect.Float32, reflect.Float64:
		if f, ok := looseFloat(text); ok {
			return f
		}
	case reflect.Int, reflect.Int8, reflect.Int16, reflect.Int32, reflect.Int64:
		if n, ok := looseInt(text); ok && !reflect.Zero(t).OverflowInt(n) {
			return n
		}
	case reflect.Uint, reflect.Uint8, reflect.Uint16, reflect.Uint32, reflect.Uint64:
		if n, ok := looseInt(text); ok && n >= 0 && !reflect.Zero(t).OverflowUint(uint64(n)) {
			return n
		}
	}
	return nil
}

func scalarText(v any) (string, bool) {
	switch v := v.(type) {
	case string:
		return v, true
	case json.Number:
		return v.String(), true
	case float64:
		return strconv.FormatFloat(v, 'f', -1, 64), true
	case bool:
		return map[bool]string{true: "1", false: "0"}[v], true
	}
	return "", false
}

func looseFloat(text string) (float64, bool) {
	f, err := strconv.ParseFloat(strings.TrimSpace(text), 64)
	return f, err == nil && !math.IsNaN(f) && !math.IsInf(f, 0)
}

func looseInt(text string) (int64, bool) {
	if n, err := strconv.ParseInt(strings.TrimSpace(text), 10, 64); err == nil {
		return n, true
	}
	f, ok := looseFloat(text)
	return int64(math.Round(f)), ok && math.Abs(f) < 1<<62
}

type replyCode int

func (c *replyCode) UnmarshalJSON(raw []byte) error {
	if string(raw) == "null" {
		return nil
	}
	*c = -1
	var n *int
	if decodeLoose(raw, &n) == nil && n != nil {
		*c = replyCode(*n)
	}
	return nil
}
