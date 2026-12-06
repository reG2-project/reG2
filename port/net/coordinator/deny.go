package main

import (
	"bufio"
	"io"
	"net/netip"
	"os"
	"strings"
)

// denyList is the -deny file: one IP prefix or address per line, or a word no listing's name may hold (any case).
// Blank lines and lines starting with # are skipped.
type denyList struct {
	prefixes []netip.Prefix
	words    []string
}

func loadDeny(path string) (*denyList, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	return parseDeny(f)
}

func parseDeny(r io.Reader) (*denyList, error) {
	d := &denyList{}
	s := bufio.NewScanner(r)
	for s.Scan() {
		line := strings.TrimSpace(s.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		if p, err := netip.ParsePrefix(line); err == nil {
			// Sources are unmapped before the check, so an IPv4-mapped prefix must be too
			if p = p.Masked(); p.Addr().Is4In6() && p.Bits() >= 96 {
				p = netip.PrefixFrom(p.Addr().Unmap(), p.Bits()-96)
			}
			d.prefixes = append(d.prefixes, p)
		} else if a, err := netip.ParseAddr(line); err == nil {
			d.prefixes = append(d.prefixes, netip.PrefixFrom(a.Unmap(), a.Unmap().BitLen()))
		} else {
			d.words = append(d.words, strings.ToLower(line))
		}
	}
	return d, s.Err()
}

func (d *denyList) denied(ip netip.Addr, name string) bool {
	if d == nil {
		return false
	}
	ip = ip.Unmap()
	for _, p := range d.prefixes {
		if p.Contains(ip) {
			return true
		}
	}
	name = strings.ToLower(name)
	for _, w := range d.words {
		if strings.Contains(name, w) {
			return true
		}
	}
	return false
}
