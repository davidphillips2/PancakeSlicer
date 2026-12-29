package cli

import (
	"cmp"
	"slices"
	"strings"
	"unicode"
)

func nameWords(name string) []string {
	return strings.FieldsFunc(strings.ToLower(name), func(r rune) bool { return !unicode.IsLetter(r) && !unicode.IsDigit(r) && r != '.' })
}

func Distance(a, b string) int {
	prev := make([]int, len(b)+1)
	for j := range prev {
		prev[j] = j
	}
	for i := 1; i <= len(a); i++ {
		cur := make([]int, len(b)+1)
		cur[0] = i
		for j := 1; j <= len(b); j++ {
			cost := 1
			if a[i-1] == b[j-1] {
				cost = 0
			}
			cur[j] = min(prev[j]+1, cur[j-1]+1, prev[j-1]+cost)
		}
		prev = cur
	}
	return prev[len(b)]
}

func wordFit(want, have string) float64 {
	long := max(len(want), len(have))
	switch {
	case want == have:
		return 1
	case min(len(want), len(have)) >= 2 && (strings.HasPrefix(have, want) || strings.HasPrefix(want, have)):
		return 0.75 + 0.2*float64(min(len(want), len(have)))/float64(long)
	case min(len(want), len(have)) >= 3 && strings.Contains(have, want):
		return 0.7
	}
	if fit := 1 - float64(Distance(want, have))/float64(long); fit >= 0.5 {
		return fit
	}
	return 0
}

func Closest(query string, names []string, limit int) []string {
	query = strings.TrimSpace(query)
	wanted := nameWords(query)
	if len(wanted) == 0 {
		return nil
	}
	total := 0
	for _, word := range wanted {
		total += len(word)
	}
	type scored struct {
		name  string
		score float64
	}
	near, seen := []scored{}, map[string]bool{}
	for _, name := range names {
		if name == "" || seen[name] {
			continue
		}
		seen[name] = true
		words, fit := nameWords(name), 0.0
		for _, want := range wanted {
			best := 0.0
			for _, have := range words {
				best = max(best, wordFit(want, have))
			}
			fit += best * float64(len(want))
		}
		fit /= float64(total)
		if whole := 1 - float64(Distance(strings.ToLower(query), strings.ToLower(name)))/float64(max(len(query), len(name))); whole > fit {
			fit = whole
		}
		if fit < 0.6 {
			continue
		}
		extra := max(0, len(words)-len(wanted))
		if strings.Contains(strings.ToLower(name), "0.4 nozzle") && !strings.Contains(query, "nozzle") {
			extra--
		}
		near = append(near, scored{name, fit - 0.02*float64(extra)})
	}
	slices.SortStableFunc(near, func(a, b scored) int { return cmp.Compare(b.score, a.score) })
	out := []string{}
	for _, n := range near[:min(limit, len(near))] {
		out = append(out, n.name)
	}
	return out
}

func DidYouMean(names []string) string {
	switch len(names) {
	case 0:
		return ""
	case 1:
		return "; did you mean " + names[0] + "?"
	}
	return "; did you mean " + strings.Join(names[:len(names)-1], ", ") + " or " + names[len(names)-1] + "?"
}
