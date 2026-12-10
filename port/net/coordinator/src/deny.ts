import { readFileSync } from 'node:fs';
import { BlockList, isIP } from 'node:net';

// The --deny file: per line an IPv4 address or prefix, or a word no listing's name may hold (any case); # comments.
export class DenyList {
  readonly blocks = new BlockList();
  readonly words: string[] = [];
  prefixes = 0;

  constructor(text: string) {
    for (const raw of text.split('\n')) {
      const line = raw.trim();
      if (!line || line.startsWith('#')) continue;
      const [net, bits] = line.split('/');
      const type = isIP(net) === 6 ? 'ipv6' : 'ipv4';
      if (isIP(net) && bits === undefined) this.blocks.addAddress(net, type);
      else if (isIP(net) && /^\d+$/.test(bits) && Number(bits) <= (type === 'ipv4' ? 32 : 128)) this.blocks.addSubnet(net, Number(bits), type);
      else {
        this.words.push(line.toLowerCase());
        continue;
      }
      this.prefixes++;
    }
  }

  static load(path: string): DenyList {
    return new DenyList(readFileSync(path, 'utf8'));
  }

  denied(ip: string, name: string): boolean {
    if (this.blocks.check(ip, isIP(ip) === 6 ? 'ipv6' : 'ipv4')) return true;
    const lower = name.toLowerCase();
    return this.words.some((w) => lower.includes(w));
  }
}
